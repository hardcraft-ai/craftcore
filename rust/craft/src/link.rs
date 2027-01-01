// SPDX-License-Identifier: Apache-2.0
//! What every chip has alike: the replies on their way out, the program's one executor, and the loop that takes lines
//! from a link and gives them to craftcore.
use core::cell::UnsafeCell;
use core::fmt::Write as _;
use core::future::Future;
use core::pin::pin;
use core::task::{Context, Poll, RawWaker, RawWakerVTable, Waker};

use craftcore::{Sink, Str};
#[cfg(not(feature = "rp"))]
use craftcore::{Craft, Device, Input, Platform};
#[cfg(not(feature = "rp"))]
use embassy_futures::select::{select3, Either3};
#[cfg(not(feature = "rp"))]
use embassy_time::Timer;

/// The replies to a line, kept until USB has taken them
pub(crate) struct Out {
    pub(crate) buf: [u8; OUT],
    pub(crate) len: usize,
}
pub(crate) const OUT: usize = if cfg!(feature = "tiny") { 384 } else { 1024 };
/// The longest line, and one more
#[cfg(not(feature = "rp"))]
const LINE: usize = if cfg!(feature = "tiny") { 128 } else { 512 };

impl Sink for Out {
    fn out(&mut self, data: &[u8]) {
        let n = data.len().min(self.buf.len() - self.len);
        self.buf[self.len..self.len + n].copy_from_slice(&data[..n]);
        self.len += n;
    }
}

#[cfg(feature = "net")]
impl core::fmt::Write for Out {
    fn write_str(&mut self, s: &str) -> core::fmt::Result {
        self.out(s.as_bytes());
        Ok(())
    }
}

/// Runs a future to its end, asleep while it waits. Every interrupt wakes the core (it sets the event that `wfe` waits
/// for), and so does a waker called from the program itself. The chips of `bare` and `esp` stay awake: not all their clocks would.
pub(crate) fn block_on<F: Future>(future: F) -> F::Output {
    #[cfg(not(feature = "esp"))]
    fn wake(_: *const ()) {
        cortex_m::asm::sev()
    }
    #[cfg(feature = "esp")]
    fn wake(_: *const ()) {}
    static VTABLE: RawWakerVTable = RawWakerVTable::new(|p| RawWaker::new(p, &VTABLE), wake, wake, |_| {});
    let mut future = pin!(future);
    // SAFETY: the waker has no data, and its functions only signal the core
    let waker = unsafe { Waker::from_raw(RawWaker::new(core::ptr::null(), &VTABLE)) };
    let mut cx = Context::from_waker(&waker);
    loop {
        if let Poll::Ready(v) = future.as_mut().poll(&mut cx) {
            return v;
        }
        #[cfg(not(any(feature = "bare", feature = "esp")))]
        cortex_m::asm::wfe();
    }
}

/// Something written once, at the start, before anything else could look at it.
pub(crate) struct Once<T>(UnsafeCell<Option<T>>);
// SAFETY: one core, and written before the interrupts have anything to do with it
unsafe impl<T> Sync for Once<T> {}
impl<T> Once<T> {
    pub(crate) const fn new() -> Self {
        Self(UnsafeCell::new(None))
    }
    /// # Safety
    ///
    /// Called once in the program's life: it gives the only reference there is.
    #[allow(clippy::mut_from_ref)]
    pub(crate) unsafe fn set(&self, value: T) -> &mut T {
        (*self.0.get()).insert(value)
    }
}

/// The version as `++ver` and `++id` tell it, which says the board too: "0.1.0 (pico)".
pub(crate) fn version_text(version: &str) -> &'static str {
    static TEXT: Once<Str<40>> = Once::new();
    // SAFETY: only from the program's start, once
    let text = unsafe { TEXT.set(Str::new()) };
    let _ = write!(text, "{version} ({})", crate::BOARD);
    text.as_str()
}

/// Where the lines come from: the USB port, or a UART.
#[cfg(not(feature = "rp"))]
pub(crate) trait Link {
    async fn next(&mut self, buf: &mut [u8; 64]) -> Event;
    async fn write(&mut self, data: &[u8]);
}

#[cfg(not(feature = "rp"))]
#[allow(dead_code)] // a UART does not have them all
pub(crate) enum Event {
    Bytes(usize),
    /// the computer let go of the port
    Gone,
    /// it asks for the board's bootloader: 1200 baud
    Loader,
    /// what came was no line: the UART was at a wrong speed
    Garbled,
}

/// What a chip does for the loop below, besides craftcore's own [`Platform`].
#[cfg(not(feature = "rp"))]
pub(crate) trait Chip: Platform {
    /// The watchdog, at least twice a second
    fn feed(&mut self);
    /// The program has run for ten seconds: the restarts before this no longer count
    fn going(&mut self) {}
    /// Was the bootloader asked for by a command? Its answer goes out first
    fn loader_asked(&self) -> bool {
        false
    }
    fn loader(&mut self) {}
}

/// Takes the lines of a link and answers them, for ever.
#[cfg(not(feature = "rp"))]
pub(crate) async fn lines<L: Link, C: Chip, D: Device>(link: &mut L, craft: &mut Craft<C, D>) {
    let mut input = Input::<LINE>::new(true);
    let mut out = Out { buf: [0; OUT], len: 0 };
    let mut bytes = [0u8; 64];
    let mut going = false;
    #[cfg(feature = "net")]
    let (mut links, mut link_bytes, mut teller) = (crate::net::Links::new(), [0u8; 128], crate::net::Teller::new());
    loop {
        #[cfg(feature = "net")]
        let network = crate::net::read(&mut link_bytes);
        #[cfg(not(feature = "net"))]
        let network = core::future::pending::<()>();
        craft.platform.feed();
        if !going && crate::ms() >= 10_000 {
            going = true;
            craft.platform.going();
        }
        match select3(link.next(&mut bytes), Timer::after_millis(500), network).await {
            Either3::First(Event::Bytes(n)) => {
                #[cfg(feature = "net")]
                teller.heard();
                for &c in &bytes[..n] {
                    craft.feed(&mut input, c, &mut out).await;
                }
            }
            Either3::First(Event::Gone) => Timer::after_millis(100).await,
            Either3::First(Event::Garbled) => input = Input::new(true),
            Either3::First(Event::Loader) => craft.platform.loader(),
            #[cfg(feature = "net")]
            Either3::Second(()) => teller.tell(&mut out, craft.name()),
            #[cfg(not(feature = "net"))]
            Either3::Second(()) => {}
            #[cfg(feature = "net")]
            Either3::Third((from, n)) => {
                for &c in &link_bytes[..n] {
                    craft.feed(links.input(from), c, &mut out).await;
                }
                crate::net::reply(from, &out.buf[..out.len]).await;
                out.len = 0;
            }
            #[cfg(not(feature = "net"))]
            Either3::Third(()) => {}
        }
        if out.len > 0 {
            link.write(&out.buf[..out.len]).await;
            out.len = 0;
        }
        if craft.platform.loader_asked() {
            Timer::after_millis(100).await;
            craft.platform.loader();
        }
    }
}
