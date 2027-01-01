// SPDX-License-Identifier: Apache-2.0
//! A board's Wi-Fi: `++wifi NAME PASSWORD` once, kept sealed, and joined again whenever the link is lost. The radio itself
//! is radio.rs's (a Pico W's and a Pico 2 W's) or esp_radio.rs's; what the board does on the network is net.rs's.
//!
//! The tasks are those of rust/hello-pico-w, as plain futures.
use core::cell::Cell;
use core::fmt::Write as _;
#[cfg(feature = "ble")]
use core::{sync::atomic::AtomicBool, task::Poll};
use core::sync::atomic::{AtomicU32, Ordering};

use craftcore::{Reply, Str};
use craftcore_store::{Fault, Random, Seal, Store};
use embassy_futures::select::{select3, Either3};
use embassy_net::Stack;
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::blocking_mutex::Mutex;
use embassy_sync::signal::Signal;
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embedded_storage::nor_flash::NorFlash;

use crate::net::PORT;

type M = CriticalSectionRawMutex;

/// A network to join; an empty name leaves the one joined
#[derive(Clone, Copy)]
struct Network {
    ssid: Str<32>,
    pass: Str<64>,
}

/// What a chip's radio does for the network
pub(crate) trait Radio {
    /// Joins a network; an empty password is for one that has none. Says how it went wrong
    async fn join(&mut self, name: &str, password: &str) -> Result<(), Link>;
    async fn leave(&mut self);
    /// Bluetooth is about to be on the same radio: what keeps it from its turns is given up. Or it has gone
    #[cfg(feature = "ble")]
    fn share(&mut self, _with: bool) {}
    /// For a board whose LED is on the radio chip
    async fn led(&mut self, _on: bool) {}
}

/// How the link is, as `++wifi` says it
#[derive(Clone, Copy, PartialEq)]
#[allow(dead_code)] // each radio has its own
pub(crate) enum Link {
    Off,
    Joining,
    NotFound,
    WrongPassword,
    /// The radio did not start
    NoRadio,
    /// The join failed with the radio's status code, or (`LINK_LOST`) the link went down after it
    Failed(u8),
    NoAddress,
    Up([u8; 4]),
}

static NETWORK: Signal<M, Network> = Signal::new();
static LINK: Mutex<M, Cell<Link>> = Mutex::new(Cell::new(Link::Off));
/// `Link::Failed`'s code for a link that went down after joining
const LINK_LOST: u8 = 0xff;
/// `Link::Failed`'s code for a join that never ended
const JOIN_TIMEOUT: u8 = 0xfe;
/// Joins tried since the network was last up, said by `++wifi` while it is not
static TRIES: AtomicU32 = AtomicU32::new(0);
/// The network's name, for `++wifi`
static SSID: Mutex<M, Cell<Str<32>>> = Mutex::new(Cell::new(Str::new()));

/// What the console was last told of the link without its asking, `Off` for nothing yet
static TOLD: Mutex<M, Cell<Link>> = Mutex::new(Cell::new(Link::Off));
/// When the last join succeeded, by crate::ms()
static JOINED: AtomicU32 = AtomicU32::new(0);

/// How a join went, to be told once without anyone asking: the address when there is one, or what went wrong. The tries
/// after the first trouble are not told of one by one, and a first try that fails is not trouble yet: the next goes
/// through as a rule. Writes the line, and says whether there was one
pub(crate) fn notice(out: &mut impl core::fmt::Write, name: &str) -> bool {
    let (now, told) = (link(), TOLD.lock(|t| t.get()));
    let tell = match now {
        Link::Up(_) => told != now,
        Link::Off | Link::Joining => false,
        // one trouble is enough until the board has been on the network
        _ if !matches!(told, Link::Off | Link::Up(_)) => false,
        Link::NoAddress => crate::ms().wrapping_sub(JOINED.load(Ordering::Relaxed)) > 10_000,
        Link::NoRadio | Link::Failed(LINK_LOST) => true,
        // a right password is refused now and then too, when the router still has the board from before its restart
        Link::WrongPassword | Link::NotFound | Link::Failed(_) => TRIES.load(Ordering::Relaxed) >= 2,
    };
    if tell {
        TOLD.lock(|t| t.set(now));
        let _ = wifi_status(out, name);
        let _ = out.write_str("\n");
    }
    tell
}

/// The radio has been told that Bluetooth is on it too
#[cfg(feature = "ble")]
static SHARED: AtomicBool = AtomicBool::new(false);

/// Waits until the Wi-Fi has made room for Bluetooth, if it is there
#[cfg(feature = "ble")]
#[allow(dead_code)] // a Pico W's radio shares itself
pub(crate) async fn shared(there: impl Fn() -> bool) {
    core::future::poll_fn(|_| if !there() || SHARED.load(Ordering::Relaxed) { Poll::Ready(()) } else { Poll::Pending }).await
}

fn link() -> Link {
    LINK.lock(|l| l.get())
}

pub(crate) fn set_link(v: Link) {
    LINK.lock(|l| l.set(v));
    crate::net::set_address(match v {
        Link::Up(ip) => Some(ip),
        _ => None,
    });
}

/// Everything on the network, for ever; `led` is what the radio's LED is to show
pub(crate) async fn run(radio: impl Radio, stack: Stack<'static>, name: &str, id: &str, led: impl Fn() -> bool) {
    embassy_futures::join::join(wifi_task(radio, stack, led), crate::net::run(stack, name, id)).await;
}

/// Waits until there is a network to join
#[cfg(feature = "esp")]
pub(crate) async fn wanted() {
    core::future::poll_fn(|_| if link() == Link::Joining { core::task::Poll::Ready(()) } else { core::task::Poll::Pending }).await
}

/// `++wifi`'s settings, in the settings' part of the flash
pub struct Settings<F: NorFlash> {
    /// None: that part could not be used
    store: Option<Store<F, 192>>,
    /// Seals the network's name and password: the key is made from this board's id
    seal: Seal<ChipRandom>,
}

impl<F: NorFlash> Settings<F> {
    pub fn new(flash: F, uid: &[u8]) -> Self {
        Self { store: Store::new(flash).ok(), seal: Seal::new(uid, "craft wifi", ChipRandom) }
    }

    /// Joins the network that was kept, if one was
    pub async fn start(&mut self) {
        let Some(store) = self.store.as_mut() else { return };
        #[cfg(feature = "ble")]
        crate::ble::switch(matches!(store.get_u32("ble").await, Ok(Some(1))));
        if let Ok(Some(kept)) = store.get_sealed(&self.seal, "wifi").await {
            if let Some(n) = network_from(kept) {
                join(n);
            }
        }
    }

    /// Keeps the network. A board that ran another program before has something else in the settings' place (the C
    /// craftcore's program is there): what is no store is erased, and the settings begin from nothing
    async fn keep(&mut self, n: &Network) -> Result<(), Fault> {
        match self.write(n).await {
            Err(Fault::Flash) => {
                self.store.as_mut().ok_or(Fault::Area)?.erase().await?;
                self.write(n).await
            }
            done => done,
        }
    }

    /// `++ble [on | off]`; `name` is the board's in the air
    #[cfg(feature = "ble")]
    pub async fn ble(&mut self, a: Option<&str>, name: &str, reply: &mut Reply<'_>) {
        if let Some(a) = a {
            let on = a == "on";
            if !on && a != "off" {
                return reply.text("error: ++ble [on | off]\n");
            }
            if !reply.trusted() {
                return crate::ble::refuse(reply, "its setting");
            }
            let kept = match self.store.as_mut() {
                Some(store) => match store.set_u32("ble", on as u32).await {
                    Err(Fault::Flash) => match store.erase().await {
                        Ok(()) => store.set_u32("ble", on as u32).await,
                        bad => bad,
                    },
                    done => done,
                },
                None => Err(Fault::Area),
            };
            if let Err(why) = kept {
                let _ = writeln!(reply, "error: could not store the setting ({why:?})");
                return;
            }
            crate::ble::switch(on);
        }
        let _ = crate::ble::status(reply, name);
    }

    async fn write(&mut self, n: &Network) -> Result<(), Fault> {
        let store = self.store.as_mut().ok_or(Fault::Area)?;
        if n.ssid.is_empty() {
            return store.remove("wifi").await;
        }
        let (ssid, pass) = (n.ssid.as_bytes(), n.pass.as_bytes());
        let mut kept = [0u8; 97];
        kept[..ssid.len()].copy_from_slice(ssid);
        kept[ssid.len() + 1..][..pass.len()].copy_from_slice(pass);
        let done = store.set_sealed(&mut self.seal, "wifi", &kept[..ssid.len() + 1 + pass.len()]).await;
        kept.fill(0);
        done
    }

    /// `++wifi [NAME PASSWORD | off]`
    pub async fn command(&mut self, a: Option<&str>, host: &str, reply: &mut Reply<'_>) {
        if let Some(a) = a {
            if !reply.trusted() {
                #[cfg(feature = "ble")]
                crate::ble::refuse(reply, "the network's settings");
                #[cfg(not(feature = "ble"))]
                reply.text("error: Wi-Fi settings can only be changed over USB\n");
                return;
            }
            let n = if a == "off" { Network { ssid: Str::new(), pass: Str::new() } } else { parse_wifi(a) };
            if let Err(why) = self.keep(&n).await {
                let _ = writeln!(reply, "error: could not store the network settings ({why:?})");
                return;
            }
            join(n);
        }
        let _ = wifi_status(reply, host);
        let _ = match link() {
            Link::Joining if reply.trusted() => writeln!(reply, ", the result comes here in a moment"),
            l => {
                // the answer has told it
                if matches!(l, Link::Up(_)) && reply.trusted() {
                    TOLD.lock(|t| t.set(l));
                }
                writeln!(reply)
            }
        };
    }
}

fn join(n: Network) {
    TRIES.store(0, Ordering::Relaxed);
    TOLD.lock(|t| t.set(Link::Off));
    SSID.lock(|s| s.set(n.ssid));
    set_link(if n.ssid.is_empty() { Link::Off } else { Link::Joining });
    NETWORK.signal(n);
}

/// The chip's random bits, for the nonce of a sealed value
struct ChipRandom;

impl Random for ChipRandom {
    async fn fill(&mut self, bytes: &mut [u8]) -> bool {
        crate::chip::random(bytes);
        true
    }
}

/// `NAME PASSWORD`, or `"A NAME" PASSWORD` for a name with spaces in it; a network without a password has none
fn parse_wifi(a: &str) -> Network {
    let (ssid, rest) = match a.strip_prefix('"') {
        Some(q) => q.split_once('"').unwrap_or((q, "")),
        None => a.split_once(' ').unwrap_or((a, "")),
    };
    let mut n = Network { ssid: Str::new(), pass: Str::new() };
    let _ = n.ssid.write_str(ssid);
    let _ = n.pass.write_str(rest.trim_start_matches(' '));
    n
}

/// What is kept: the name, a zero byte, the password
fn network_from(kept: &[u8]) -> Option<Network> {
    let at = kept.iter().position(|&b| b == 0)?;
    let (ssid, pass) = (core::str::from_utf8(&kept[..at]).ok()?, core::str::from_utf8(&kept[at + 1..]).ok()?);
    let mut n = Network { ssid: Str::new(), pass: Str::new() };
    let _ = n.ssid.write_str(ssid);
    let _ = n.pass.write_str(pass);
    Some(n)
}

/// How the Wi-Fi link is, in one line without its end: `++wifi`'s answer
pub(crate) fn wifi_status(out: &mut impl core::fmt::Write, name: &str) -> core::fmt::Result {
    let ssid = SSID.lock(|s| s.get());
    match link() {
        Link::Off => write!(out, "wifi off"),
        Link::Up(ip) => write!(
            out,
            "wifi {}: up, {}.{}.{}.{} port {PORT} ({name}.local), console http://{name}.local/{}",
            ssid.as_str(),
            ip[0],
            ip[1],
            ip[2],
            ip[3],
            if crate::net::client() { ", client connected" } else { "" }
        ),
        l => {
            write!(out, "wifi {}: ", ssid.as_str())?;
            match l {
                Link::Joining => write!(out, "joining"),
                Link::NoRadio => write!(out, "the radio did not start; ++rst tries again"),
                Link::NotFound => write!(out, "network not found"),
                Link::WrongPassword => write!(out, "wrong password"),
                Link::NoAddress => write!(out, "no address yet"),
                Link::Failed(LINK_LOST) => write!(out, "failed, the link went down after joining"),
                Link::Failed(JOIN_TIMEOUT) => write!(out, "failed, the join did not end in 15 s"),
                Link::Failed(status) => write!(out, "failed, the radio's join status {status}"),
                Link::Off | Link::Up(_) => Ok(()),
            }?;
            match TRIES.load(Ordering::Relaxed) {
                n @ 2.. => write!(out, " (try {n})"),
                _ => Ok(()),
            }
        }
    }
}

/// Joins the network it is given and keeps the link: a lost link, or a network not found, is tried again every ten
/// seconds. Sets the LED, if it is the radio chip's.
async fn wifi_task(mut radio: impl Radio, stack: Stack<'static>, led: impl Fn() -> bool) -> ! {
    let mut want: Option<Network> = None;
    let mut shown = false;
    let (mut joined, mut again, mut retry_at) = (false, false, Instant::now());
    // The once-a-second look at the link has a deadline of its own: a timer made afresh at every turn of the loop
    // never ran out while the LED blinked faster than that, and the link was then neither watched nor tried again
    let mut tick = Instant::now();
    // when the last join ended: the network stack sees the link up a moment after it, not at once
    let mut joined_at = Instant::now();
    loop {
        #[cfg(feature = "ble")]
        if crate::ble::active() != SHARED.load(Ordering::Relaxed) {
            radio.share(crate::ble::active());
            SHARED.store(crate::ble::active(), Ordering::Relaxed);
        }
        if again {
            again = false;
            if joined {
                radio.leave().await;
                joined = false;
            }
            match want {
                Some(n) if !n.ssid.is_empty() => {
                    set_link(Link::Joining);
                    TRIES.store(TRIES.load(Ordering::Relaxed) + 1, Ordering::Relaxed);
                    // A join waits for the radio's events: once in sixty starts on the board tried the last never
                    // came, and the join waited for ever
                    let result = with_timeout(Duration::from_secs(15), radio.join(n.ssid.as_str(), n.pass.as_str())).await;
                    (tick, joined_at) = (Instant::now(), Instant::now());
                    let result = match result {
                        Ok(r) => r,
                        Err(_) => {
                            // the radio may hold half a join: it is left before the next
                            joined = true;
                            Err(Link::Failed(JOIN_TIMEOUT))
                        }
                    };
                    match result {
                        Ok(()) => {
                            joined = true;
                            JOINED.store(crate::ms(), Ordering::Relaxed);
                            set_link(Link::NoAddress);
                        }
                        Err(why) => {
                            let wrong = why == Link::WrongPassword && TRIES.load(Ordering::Relaxed) >= 2;
                            set_link(why);
                            retry_at = Instant::now() + if wrong { Duration::from_secs(10) } else { retry_after() };
                        }
                    }
                }
                _ => set_link(Link::Off),
            }
        }
        match select3(changed(&led, shown), NETWORK.wait(), Timer::at(tick + Duration::from_secs(1))).await {
            Either3::First(on) => {
                shown = on;
                radio.led(on).await;
            }
            Either3::Second(n) => {
                want = Some(n);
                again = true;
            }
            Either3::Third(()) => {
                tick = Instant::now();
                match link() {
                    Link::NoAddress if !stack.is_link_up() && tick < joined_at + Duration::from_secs(5) => {}
                    Link::NoAddress | Link::Up(_) if !stack.is_link_up() => {
                        retry_at = Instant::now() + retry_after();
                        set_link(Link::Failed(LINK_LOST));
                    }
                    Link::NoAddress | Link::Up(_) => {
                        set_link(match stack.config_v4() {
                            Some(c) => {
                                TRIES.store(0, Ordering::Relaxed);
                                Link::Up(c.address.address().octets())
                            }
                            None => Link::NoAddress,
                        });
                    }
                    Link::NotFound | Link::WrongPassword | Link::Failed(_) => again = Instant::now() >= retry_at,
                    Link::Off | Link::Joining | Link::NoRadio => {}
                }
            }
        }
    }
}

/// Waits until the LED is to be other than it is. No waker is kept: led() wakes the core, and the program's futures are
/// then all looked at
async fn changed(led: &impl Fn() -> bool, shown: bool) -> bool {
    core::future::poll_fn(|_| if led() != shown { core::task::Poll::Ready(!shown) } else { core::task::Poll::Pending }).await
}

/// How long to wait before joining again. The first join after a start fails now and then (the radio's status 1,
/// one start in five on the board tried) and the next goes through, so the first tries come soon, then every 10 s
fn retry_after() -> Duration {
    Duration::from_secs(match TRIES.load(Ordering::Relaxed) {
        0 | 1 => 1,
        2 => 2,
        3 => 5,
        _ => 10,
    })
}
