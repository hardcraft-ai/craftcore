// SPDX-License-Identifier: Apache-2.0
//! The boards whose chips no Rust driver library knows of: what `craft` offers is here on the chip's own registers, as in
//! craftcore's C ports of the same boards (fw-*). Each chip has a file in bare/; the clock, the start and the platform's
//! side of craftcore are alike. A program reaches the rest of the chip with [`reg`].
use core::cell::Cell;
use core::future::Future;
use core::marker::PhantomData;
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};
use core::task::Waker;

use cortex_m::peripheral::NVIC;
use craftcore::{Craft, Device, Info, Platform, Reply};
use critical_section::Mutex;

use crate::link::{block_on, version_text, Chip};

#[cfg_attr(feature = "cc2652", path = "bare/cc26x2.rs")]
#[cfg_attr(feature = "efr32", path = "bare/efr32.rs")]
#[cfg_attr(feature = "max32657", path = "bare/max32.rs")]
#[cfg_attr(feature = "sam", path = "bare/sam.rs")]
#[cfg_attr(feature = "nucleo_wl33cc1", path = "bare/stm32wl3.rs")]
mod part;

use part::{BUTTON, FW, LED};
pub use part::{millivolts, temperature, ANALOG_PINS, A_PIN, BOARD};
pub(crate) use part::{pin_is_output, pin_mode, pin_number, pin_read, pin_write, uart_ready, uart_send};
#[cfg(feature = "simg301")]
pub(crate) use part::uart_garbled;

// ---- registers

/// A register of the chip. See [`reg`].
#[derive(Clone, Copy)]
pub struct Reg<T = u32>(usize, PhantomData<T>);

/// The register at an address of the chip's reference manual: 32 bits wide, or `reg::<u16>`, `reg::<u8>`.
///
/// # Safety
///
/// The address is a register of that width, whose clock is on, and what is written to it keeps the program's memory whole.
pub const unsafe fn reg<T>(at: usize) -> Reg<T> {
    Reg(at, PhantomData)
}
/// For the chips' own files: the addresses are the ones in their makers' headers
const fn r(at: usize) -> Reg<u32> {
    Reg(at, PhantomData)
}
#[allow(dead_code)]
const fn r16(at: usize) -> Reg<u16> {
    Reg(at, PhantomData)
}
#[allow(dead_code)]
const fn r8(at: usize) -> Reg<u8> {
    Reg(at, PhantomData)
}

impl<T: Copy> Reg<T> {
    pub fn read(self) -> T {
        // SAFETY: the maker of this value said that it is a register
        unsafe { (self.0 as *const T).read_volatile() }
    }
    pub fn write(self, value: T) {
        // SAFETY: as above
        unsafe { (self.0 as *mut T).write_volatile(value) }
    }
    /// Read, changed and written back, with no interrupt in between
    pub fn modify(self, f: impl FnOnce(T) -> T) {
        critical_section::with(|_| self.write(f(self.read())));
    }
}
impl<T: Copy + core::ops::BitOr<Output = T> + core::ops::BitAnd<Output = T> + core::ops::Not<Output = T> + PartialEq + Default> Reg<T> {
    pub fn set(self, bits: T) {
        self.modify(|v| v | bits);
    }
    pub fn clear(self, bits: T) {
        self.modify(|v| v & !bits);
    }
    /// Is any of these bits up?
    pub fn has(self, bits: T) -> bool {
        self.read() & bits != T::default()
    }
}

// ---- time: the core's own timer counts milliseconds, and what it has got to tells the microseconds between them

struct Clock(Mutex<Cell<u64>>);
embassy_time_driver::time_driver_impl!(static CLOCK: Clock = Clock(Mutex::new(Cell::new(0))));

const SYST_CSR: Reg = r(0xe000_e010);
const SYST_RVR: Reg = r(0xe000_e014);
const SYST_CVR: Reg = r(0xe000_e018);
const ICSR: Reg = r(0xe000_ed04);
const PENDSTSET: u32 = 1 << 26;
const TICK: u32 = part::HZ / 1000;

fn clock_start() {
    SYST_RVR.write(TICK - 1);
    SYST_CVR.write(0);
    SYST_CSR.write(7);
}

impl embassy_time_driver::Driver for Clock {
    fn now(&self) -> u64 {
        critical_section::with(|cs| {
            let mut ms = self.0.borrow(cs).get();
            let mut left = SYST_CVR.read();
            if ICSR.has(PENDSTSET) {
                left = SYST_CVR.read(); // round it went, and its interrupt has not been taken yet
                ms += 1;
            }
            ms * 1000 + ((TICK - 1 - left) / (part::HZ / 1_000_000)) as u64
        })
    }
    /// Nothing to do: on these chips the program never sleeps, and looks at all its timers again and again
    fn schedule_wake(&self, _: u64, _: &Waker) {}
}

#[cortex_m_rt::exception]
fn SysTick() {
    critical_section::with(|cs| {
        let ms = CLOCK.0.borrow(cs);
        ms.set(ms.get() + 1);
    });
}

/// For the chip's registers that want a moment, before or after something
fn wait_us(us: u32) {
    let from = embassy_time_driver::now();
    while embassy_time_driver::now() - from <= us as u64 {}
}

// ---- interrupts: the UART's only

type Handler = unsafe extern "C" fn();
extern "C" {
    fn DefaultHandler();
}
#[used]
#[unsafe(link_section = ".vector_table.interrupts")]
#[unsafe(no_mangle)]
static __INTERRUPTS: [Handler; part::IRQS] = {
    let mut all: [Handler; part::IRQS] = [DefaultHandler; part::IRQS];
    all[part::UART_IRQ as usize] = uart_interrupt;
    all
};

#[derive(Clone, Copy)]
struct Irq(u16);
// SAFETY: the chip has this interrupt, by the table above
unsafe impl cortex_m::interrupt::InterruptNumber for Irq {
    fn number(self) -> u16 {
        self.0
    }
}

unsafe extern "C" fn uart_interrupt() {
    part::uart_interrupt(|c| crate::uart::RECEIVED.push(c));
}

// ---- the LED and the button

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED.
pub fn led(on: bool) {
    pin_write(LED.0, on == LED.1);
    LED_ON.store(on, Relaxed);
}
pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}

/// The board's button: true while pressed. False on a board where craft knows of none.
pub fn button() -> bool {
    BUTTON.is_some_and(|n| !pin_read(n))
}

// ---- craftcore's side

/// A fault: the program starts again
pub(crate) fn crashed() -> ! {
    part::restart()
}

struct Board;

impl Platform for Board {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        part::uid(out)
    }
    fn reboot(&mut self) {
        while !part::uart_sent() {}
        wait_us(5000);
        part::restart();
    }
    fn led(&mut self, on: bool) {
        led(on);
    }
    fn led_state(&self) -> bool {
        led_state()
    }
    fn ms(&self) -> Option<u32> {
        Some(crate::ms())
    }
    async fn fw(&mut self, _args: Option<&str>, reply: &mut Reply<'_>) {
        reply.text(FW);
        reply.text(": no update bootloader on this board: a program goes in through the debug port\n");
    }
}

impl Chip for Board {
    fn feed(&mut self) {
        part::dog_feed();
    }
}

/// What [`main!`](crate::main) starts.
#[doc(hidden)]
pub fn start<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) -> ! {
    part::clocks();
    clock_start();
    // SAFETY: nothing here relies on interrupts being masked; the ROM of some chips starts a program with them so
    unsafe { cortex_m::interrupt::enable() };
    part::dog_start();
    led(false);
    pin_mode(LED.0, true, crate::Pull::None);
    if let Some(n) = BUTTON {
        pin_mode(n, false, crate::Pull::Up);
    }
    part::uart_start();
    NVIC::unpend(Irq(part::UART_IRQ));
    // SAFETY: the ring that its handler writes to is always there
    unsafe { NVIC::unmask(Irq(part::UART_IRQ)) };

    let info = Info { name, title: name, what: name, fw: FW, version: version_text(version) };
    let mut craft = Craft::new(info, Board, device);
    block_on(crate::uart::run(&mut craft, app));
    unreachable!()
}
