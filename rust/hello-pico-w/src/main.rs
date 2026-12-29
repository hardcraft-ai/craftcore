// SPDX-License-Identifier: Apache-2.0
//! hello on a Raspberry Pi Pico W (RP2040 and CYW43439), in Rust: craftcore's line protocol on the Pico's own USB,
//! as a serial port, and over Wi-Fi on TCP port 5025, and these commands of its own:
//!
//!   ++wifi [NAME PASSWORD | off]   join a network; alone it says how the link is. Kept sealed in the flash
//!   ++blink [ms]                   blink the LED every ms milliseconds; 0 stops. Kept over a restart and an update
//!   ++bootsel                      restart into the Pico's own USB drive, to put another program on it
//!   ++last                         why the start before ended: a panic or a way to BOOTSEL
//!   ++panic                        a panic on purpose, for tests: a restart, the third in a row BOOTSEL
//!
//! Any other line is answered with "hello, " and the line. A datagram "++id" to UDP port 5025 is answered with the
//! `++id` line, so one broadcast finds every device on the network. The watchdog runs from the start.
//!
//! The program lives in slot A of the update bootloader (../boot-rp2040), and `++fw` takes the next one over USB.
#![no_std]
#![no_main]

mod radio_spi;

use core::cell::{Cell, RefCell};
use core::fmt::Write as _;
use portable_atomic::{AtomicBool, AtomicU32, Ordering};

use craftcore::fw::Update;
use craftcore::mdns::{self, Host as MdnsHost, To};
use craftcore::web::{self, Event, Frames, Request};
use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink, Str};
use craftcore_boot::layout::RP2040_2M as LAYOUT;
use craftcore_boot::{BootSlots, Part};
use craftcore_store::{Fault, Random, Seal, Store};
use cyw43::JoinOptions;
use embassy_executor::Spawner;
use embassy_futures::join::join;
use embassy_futures::select::{select, select3, select4, Either, Either3, Either4};
use embassy_net::tcp::{State, TcpSocket};
use embassy_net::udp::{PacketMetadata, UdpSocket};
use embassy_net::{IpAddress, IpEndpoint, Ipv4Address, Stack, StackResources};
use embassy_rp::clocks::RoscRng;
use embassy_rp::flash::{Blocking, Flash};
use embassy_rp::gpio::{Level, Output};
use embassy_rp::peripherals::{DMA_CH0, FLASH, PIO0, USB};
use embassy_rp::pio::Pio;
use embassy_rp::watchdog::Watchdog;
use embassy_rp::{bind_interrupts, dma, pio, rom_data, usb};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::blocking_mutex::Mutex;
use embassy_sync::pipe::Pipe;
use embassy_sync::signal::Signal;
use embassy_sync::watch::Watch;
use trouble_host::prelude::*;
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embassy_usb::class::cdc_acm::{self, CdcAcmClass};
use embassy_usb::Builder;
use static_cell::StaticCell;

bind_interrupts!(struct Irqs {
    USBCTRL_IRQ => usb::InterruptHandler<USB>;
    PIO0_IRQ_0 => pio::InterruptHandler<PIO0>;
    DMA_IRQ_0 => dma::InterruptHandler<DMA_CH0>;
});

/// The ids the Pico SDK's own USB serial port has
const USB_VID: u16 = 0x2e8a;
const USB_PID: u16 = 0x000a;
/// A computer that sets this speed on the port asks for the boot ROM's drive, as the Pico SDK has it
const BOOTSEL_BAUD: u32 = 1200;
/// The line protocol's TCP port, and the UDP port that answers "++id": the C firmware's
const PORT: u16 = 5025;
const PACKET: usize = 64;
const DOG: Duration = Duration::from_secs(4);
/// The board's name in an update file: an image built for another board is refused
const TARGET: &str = "pico_w_rust";
const FLASH_SIZE: usize = 2 * 1024 * 1024;
type PicoFlash = Flash<'static, FLASH, Blocking, FLASH_SIZE>;
type M = CriticalSectionRawMutex;

// ---- What the tasks share ----

/// A network to join; an empty name leaves the one joined
#[derive(Clone, Copy)]
struct Network {
    ssid: Str<32>,
    pass: Str<64>,
}

/// How the link is, as `++wifi` says it
#[derive(Clone, Copy, PartialEq)]
enum Link {
    Off,
    Joining,
    NotFound,
    WrongPassword,
    /// The join failed with the radio's status code, or (`LINK_LOST`) the link went down after it
    Failed(u8),
    NoAddress,
    Up([u8; 4]),
}

static NETWORK: Signal<M, Network> = Signal::new();
static LED: Signal<M, bool> = Signal::new();
static LINK: Mutex<M, Cell<Link>> = Mutex::new(Cell::new(Link::Off));
/// `Link::Failed`'s code for a link that went down after joining
const LINK_LOST: u8 = 0xff;
/// `Link::Failed`'s code for a join that never ended
const JOIN_TIMEOUT: u8 = 0xfe;
/// Joins tried since the network was last up, said by `++wifi` while it is not
static TRIES: AtomicU32 = AtomicU32::new(0);
/// Bytes from the TCP client to the line protocol, and its replies back
static TCP_IN: Pipe<M, 512> = Pipe::new();
static TCP_OUT: Pipe<M, 1024> = Pipe::new();
/// Set when a new client has connected: the line it had begun is dropped
static TCP_NEW: AtomicBool = AtomicBool::new(false);
static TCP_CLIENT: AtomicBool = AtomicBool::new(false);
/// The same for the web page's WebSocket; each new one takes a new number, and an older one sees it and goes
static WS_IN: Pipe<M, 512> = Pipe::new();
static WS_OUT: Pipe<M, 1024> = Pipe::new();
static WS_NEW: AtomicBool = AtomicBool::new(false);
static WS_GEN: AtomicU32 = AtomicU32::new(0);
/// The newest client's number, watched by the older one: it goes at once, before it can take the new one's replies
static WS_NEWEST: Watch<M, u32, WEB_TASKS> = Watch::new();

/// The same for Bluetooth: a write to the Command characteristic, and the replies sent as notifications
static BLE_IN: Pipe<M, 512> = Pipe::new();
static BLE_OUT: Pipe<M, 1024> = Pipe::new();
static BLE_NEW: AtomicBool = AtomicBool::new(false);
/// How Bluetooth is, for `++ble`
static BLE_STATE: Mutex<M, Cell<Str<80>>> = Mutex::new(Cell::new(Str::new()));
fn set_ble(args: core::fmt::Arguments) {
    let mut s = Str::<80>::new();
    let _ = s.write_fmt(args);
    BLE_STATE.lock(|c| c.set(s));
}
/// The Bluetooth link is encrypted: its lines are trusted as USB's are
static BLE_SECURE: AtomicBool = AtomicBool::new(false);
/// A line from Bluetooth is being taken: a refusal for want of trust asks the computer to pair
static FROM_BLE: AtomicBool = AtomicBool::new(false);
static ASK_SECURITY: Signal<M, ()> = Signal::new();
/// The words of a refusal over Bluetooth before pairing, which it starts
fn refuse_unpaired(reply: &mut Reply<'_>, what: &str) -> bool {
    if !FROM_BLE.load(Ordering::Relaxed) {
        return false;
    }
    ASK_SECURITY.signal(());
    let _ = writeln!(reply, "error: {what} over Bluetooth needs an encrypted link: accept the pairing on the computer, then send it again");
    true
}
/// Requests the attribute server refused for want of security (the last one's code)
static BLE_REFUSED: AtomicU32 = AtomicU32::new(0);
/// The network's name, for `++wifi` and Bluetooth's Status
static SSID: Mutex<M, Cell<Str<32>>> = Mutex::new(Cell::new(Str::new()));

/// The console page, gzipped by build.rs from console/index.html
static PAGE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/page.html.gz"));
const WEB_PORT: u16 = 80;

fn link() -> Link {
    LINK.lock(|l| l.get())
}

fn set_link(v: Link) {
    LINK.lock(|l| l.set(v));
}

// ---- The board ----

struct Board<'a> {
    dog: &'a RefCell<Watchdog>,
    uid: [u8; 8],
    /// The LED is on the radio chip: the Wi-Fi task sets it
    led: bool,
    bootsel: bool,
    update: Update<BootSlots<'a, PicoFlash>>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..8].copy_from_slice(&self.uid);
        8
    }
    fn reboot(&mut self) {
        self.dog.borrow_mut().trigger_reset();
    }
    fn led(&mut self, on: bool) {
        self.led = on;
        LED.signal(on);
    }
    fn led_state(&self) -> bool {
        self.led
    }
    fn ms(&self) -> Option<u32> {
        Some(Instant::now().as_millis() as u32)
    }
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if is_cmd(line, "panic").is_some() {
            // for tests of what follows a panic: over USB or Bluetooth only, as BOOTSEL
            if reply.trusted() {
                panic!("asked");
            } else if !refuse_unpaired(reply, "++panic") {
                reply.text("error: over USB or Bluetooth only\n");
            }
            return true;
        }
        if is_cmd(line, "bootsel").is_none() {
            return false;
        }
        if reply.trusted() {
            reply.text("ok, the Pico's drive comes up in a moment\n");
            self.bootsel = true;
        } else if !refuse_unpaired(reply, "BOOTSEL") {
            reply.text("error: over USB or Bluetooth only\n");
        }
        true
    }
    fn help(&self) -> &str {
        "++wifi [NAME PASSWORD | off]  ++bootsel (to the Pico's own USB drive)  "
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.update.command(args, reply).await
    }
}

/// The ring oscillator's random bits, for the nonce of a sealed value
struct ChipRandom;

impl Random for ChipRandom {
    async fn fill(&mut self, bytes: &mut [u8]) -> bool {
        RoscRng.fill_bytes(bytes);
        true
    }
}

struct Hello<'a> {
    blink_ms: u32,
    /// None: the settings' part of the flash could not be used
    store: Option<Store<Part<'a, PicoFlash>, 192>>,
    /// Seals the network's name and password: the key is made from this board's id
    seal: Seal<ChipRandom>,
    /// The device's own name on the network, without `.local`
    name: Str<32>,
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

impl Hello<'_> {
    async fn wifi(&mut self, a: Option<&str>, reply: &mut Reply<'_>) {
        if let Some(a) = a {
            if !reply.trusted() {
                if !refuse_unpaired(reply, "changing Wi-Fi") {
                    reply.text("error: Wi-Fi settings can only be changed over USB or Bluetooth\n");
                }
                return;
            }
            let n = if a == "off" { Network { ssid: Str::new(), pass: Str::new() } } else { parse_wifi(a) };
            let mut kept = [0u8; 97];
            let len = n.ssid.as_bytes().len() + 1 + n.pass.as_bytes().len();
            kept[..n.ssid.as_bytes().len()].copy_from_slice(n.ssid.as_bytes());
            kept[n.ssid.as_bytes().len() + 1..len].copy_from_slice(n.pass.as_bytes());
            let stored = match self.store.as_mut() {
                Some(store) if n.ssid.is_empty() => store.remove("wifi").await,
                Some(store) => store.set_sealed(&mut self.seal, "wifi", &kept[..len]).await,
                None => Err(Fault::Flash),
            };
            kept.fill(0);
            if stored.is_err() {
                reply.text("error: could not store the network settings\n");
                return;
            }
            SSID.lock(|s| s.set(n.ssid));
            set_link(if n.ssid.is_empty() { Link::Off } else { Link::Joining });
            NETWORK.signal(n);
        }
        let _ = wifi_status(reply, self.name.as_str());
        let _ = writeln!(reply);
    }
}

/// How the Wi-Fi link is, in one line without its end: `++wifi`'s answer and Bluetooth's Status
fn wifi_status(out: &mut impl core::fmt::Write, name: &str) -> core::fmt::Result {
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
            if TCP_CLIENT.load(Ordering::Relaxed) { ", client connected" } else { "" }
        ),
        l => {
            write!(out, "wifi {}: ", ssid.as_str())?;
            match l {
                Link::Joining => write!(out, "joining"),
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

impl Device for Hello<'_> {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if let Some(a) = is_cmd(line, "wifi") {
            self.wifi(a, reply).await;
            return true;
        }
        if is_cmd(line, "last").is_some() {
            let [why, ms] = LAST.lock(|c| c.get());
            let step = STEPS.get((why & 0xff) as usize).copied().unwrap_or("?");
            let n = (why >> 8) & 0xff;
            let then = if n >= PANICS_TO_BOOTSEL { "BOOTSEL" } else { "a restart" };
            let _ = match why & 0xffff_0000 {
                LAST_PANIC => writeln!(
                    reply,
                    "last start: a panic at {ms} ms, at {step}; {n} in a row, then {then}"
                ),
                LAST_NO_USB => writeln!(reply, "last start: no computer took it in 15 s, then BOOTSEL"),
                LAST_BAUD => writeln!(reply, "last start: the port set to {BOOTSEL_BAUD} baud, then BOOTSEL"),
                LAST_ASKED => writeln!(reply, "last start: ++bootsel"),
                _ => writeln!(reply, "last start: no BOOTSEL of its own"),
            };
            return true;
        }
        if is_cmd(line, "ble").is_some() {
            let r = BLE_REFUSED.load(Ordering::Relaxed);
            let _ = writeln!(
                reply,
                "ble {}; {} requests refused (last 0x{:02x})",
                BLE_STATE.lock(|c| c.get()).as_str(),
                r >> 8,
                r & 0xff
            );
            return true;
        }
        let Some(a) = is_cmd(line, "blink") else { return false };
        match a {
            Some(a) => {
                self.blink_ms = craftcore::atoi(a).max(0) as u32;
                let stored = match self.store.as_mut() {
                    Some(store) => store.set_u32("blink", self.blink_ms).await.is_ok(),
                    None => false,
                };
                if !stored {
                    reply.text("error: not stored, it lasts until the next restart\n");
                }
            }
            None => reply.int(self.blink_ms as i32),
        }
        true
    }
    async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
        reply.text("hello, ");
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++blink [ms] (kept over a restart)\n++ble  how Bluetooth is\n++last  why the start before ended (a panic, BOOTSEL)\n++panic  a panic, for tests: a restart, the third in a row BOOTSEL\n"
    }
}

const INFO: Info = Info {
    name: "hello",
    title: "Hello",
    what: "Hello on a Pico W, in Rust",
    fw: "fw-rust-pico-w",
    version: env!("CARGO_PKG_VERSION"),
};

/// The replies to a line, kept until the link has taken them
struct Out {
    buf: [u8; 1024],
    len: usize,
}

impl Sink for Out {
    fn out(&mut self, data: &[u8]) {
        let n = data.len().min(self.buf.len() - self.len);
        self.buf[self.len..self.len + n].copy_from_slice(&data[..n]);
        self.len += n;
    }
}

struct Seen<'a>(&'a Cell<bool>);

impl embassy_usb::Handler for Seen<'_> {
    fn configured(&mut self, configured: bool) {
        self.0.set(configured);
    }
}

/// Why the program left for the boot ROM's drive, kept over that start in the watchdog's third and fourth scratch
/// registers, and read back by `++last` after the next start: the reason with the step of the start it had reached,
/// and the milliseconds since the start. Not the first two: the boot ROM's way to its drive writes its own two
/// arguments there (tried: a reason kept in the second was gone after `++bootsel`), and the first is the
/// bootloader's count of starts too
const LAST_PANIC: u32 = 0xdead_0000;
const LAST_NO_USB: u32 = 0x05b0_0000;
const LAST_BAUD: u32 = 0x1200_0000;
const LAST_ASKED: u32 = 0xa5ed_0000;
static LAST: Mutex<M, Cell<[u32; 2]>> = Mutex::new(Cell::new([0; 2]));
/// How far the start has come, for `++last`: 1 the radio's firmware loading, 2 its CLM, 3 the network's tasks,
/// 4 Bluetooth's, 5 USB, 6 the main loop
static STEP: AtomicU32 = AtomicU32::new(0);
const STEPS: [&str; 7] = ["start", "radio firmware", "radio CLM", "network tasks", "Bluetooth", "USB", "main loop"];

/// Keeps why the program stops, for `++last` after the next start: the reason with the step reached (and for a
/// panic how many in a row), and the milliseconds since the start
fn last_words(reason: u32) {
    let words = [reason | STEP.load(Ordering::Relaxed), Instant::now().as_millis() as u32];
    for (i, w) in words.into_iter().enumerate() {
        // SAFETY: the RP2040's watchdog at 0x4005_8000, its scratch registers 2 and 3 at 0x14 and 0x18: plain
        // registers that nothing else uses at this point, the program is leaving
        unsafe { core::ptr::write_volatile((0x4005_8014 + 4 * i) as *mut u32, w) };
    }
}

fn leave(reason: u32) -> ! {
    last_words(reason);
    rom_data::reset_to_usb_boot(0, 0);
    loop {
        cortex_m::asm::nop();
    }
}

// ---- Tasks ----

type Radio = cyw43::Runner<'static, cyw43::SpiBus<Output<'static>, radio_spi::RadioSpi<'static, PIO0, 0>>>;

#[embassy_executor::task]
async fn radio_task(runner: Radio) -> ! {
    runner.run().await
}

#[embassy_executor::task]
async fn net_task(mut runner: embassy_net::Runner<'static, cyw43::NetDriver<'static>>) -> ! {
    runner.run().await
}

/// Joins the network it is given and keeps the link: a lost link, or a network not found, is tried again every ten
/// seconds. Sets the LED, which is the radio chip's.
#[embassy_executor::task]
async fn wifi_task(mut control: cyw43::Control<'static>, stack: Stack<'static>) -> ! {
    let mut want: Option<Network> = None;
    let (mut joined, mut again, mut retry_at) = (false, false, Instant::now());
    // The once-a-second look at the link has a deadline of its own: a timer made afresh at every turn of the loop
    // never ran out while the LED blinked faster than that, and the link was then neither watched nor tried again
    let mut tick = Instant::now();
    // when the last join ended: the network stack sees the link up a moment after it, not at once
    let mut joined_at = Instant::now();
    loop {
        if again {
            again = false;
            if joined {
                control.leave().await;
                joined = false;
            }
            match want {
                Some(n) if !n.ssid.is_empty() => {
                    set_link(Link::Joining);
                    TRIES.add(1, Ordering::Relaxed);
                    let options =
                        if n.pass.is_empty() { JoinOptions::new_open() } else { JoinOptions::new(n.pass.as_bytes()) };
                    // A join waits for the radio's events: once in sixty starts on the board tried the last never
                    // came, and the join waited for ever
                    let result = with_timeout(Duration::from_secs(15), control.join(n.ssid.as_str(), options)).await;
                    (tick, joined_at) = (Instant::now(), Instant::now());
                    let result = match result {
                        Ok(r) => r,
                        Err(_) => {
                            // the radio may hold half a join: it is left before the next
                            joined = true;
                            Err(cyw43::JoinError::JoinFailure(JOIN_TIMEOUT))
                        }
                    };
                    match result {
                        Ok(()) => {
                            joined = true;
                            // the radio passes multicast frames up only for addresses it is told: mDNS's group
                            let _ = control.add_multicast_address([0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb]).await;
                            set_link(Link::NoAddress);
                        }
                        Err(e) => {
                            let wrong = matches!(e, cyw43::JoinError::AuthenticationFailure);
                            set_link(match e {
                                cyw43::JoinError::NetworkNotFound => Link::NotFound,
                                cyw43::JoinError::AuthenticationFailure => Link::WrongPassword,
                                cyw43::JoinError::JoinFailure(status) => Link::Failed(status),
                            });
                            retry_at = Instant::now() + if wrong { Duration::from_secs(10) } else { retry_after() };
                        }
                    }
                }
                _ => set_link(Link::Off),
            }
        }
        match select3(LED.wait(), NETWORK.wait(), Timer::at(tick + Duration::from_secs(1))).await {
            Either3::First(on) => control.gpio_set(0, on).await,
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
                    Link::Off | Link::Joining => {}
                }
            }
        }
    }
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

/// Waits for a client on the socket that listens. `accept` puts it to listen; when that wait was given up for
/// something else, the socket listens still, and is watched until a client has come.
async fn incoming(socket: &mut TcpSocket<'_>) -> bool {
    if socket.state() == State::Closed {
        return socket.accept(PORT).await.is_ok();
    }
    while matches!(socket.state(), State::Listen | State::SynReceived) {
        Timer::after_millis(20).await;
    }
    socket.state() == State::Established
}

/// The line protocol's TCP port, one client at a time: a new client takes the place of the last, as in the C
/// firmware. Two sockets: one serves, the other listens. Bytes go through the pipes to the main loop and back.
#[embassy_executor::task]
async fn tcp_task(stack: Stack<'static>) -> ! {
    let (mut rx_a, mut tx_a, mut rx_b, mut tx_b) = ([0u8; 1024], [0u8; 1024], [0u8; 1024], [0u8; 1024]);
    let mut a = TcpSocket::new(stack, &mut rx_a, &mut tx_a);
    let mut b = TcpSocket::new(stack, &mut rx_b, &mut tx_b);
    let (mut buf, mut reply) = ([0u8; 128], [0u8; 128]);
    let mut swapped = false;
    loop {
        let (serving, listening) = if swapped { (&mut b, &mut a) } else { (&mut a, &mut b) };
        let client = TCP_CLIENT.load(Ordering::Relaxed);
        let new = if !client {
            incoming(listening).await
        } else {
            match select3(serving.read(&mut buf), TCP_OUT.read(&mut reply), incoming(listening)).await {
                Either3::First(Ok(0) | Err(_)) => {
                    serving.abort();
                    let _ = with_timeout(Duration::from_secs(1), serving.flush()).await;
                    TCP_CLIENT.store(false, Ordering::Relaxed);
                    false
                }
                Either3::First(Ok(n)) => {
                    // the main loop takes what fits; a client that sends faster than lines are handled waits
                    let mut rest = &buf[..n];
                    while !rest.is_empty() {
                        let k = TCP_IN.write(rest).await;
                        rest = &rest[k..];
                    }
                    false
                }
                Either3::Second(n) => {
                    let mut rest = &reply[..n];
                    while !rest.is_empty() {
                        match serving.write(rest).await {
                            Ok(k) if k > 0 => rest = &rest[k..],
                            _ => break,
                        }
                    }
                    let _ = serving.flush().await;
                    false
                }
                Either3::Third(ok) => {
                    serving.abort();
                    let _ = with_timeout(Duration::from_millis(200), serving.flush()).await;
                    ok
                }
            }
        };
        if new {
            // the listening socket has its client: it serves from now on, and the other one listens
            let (serving, _) = if swapped { (&mut a, &mut b) } else { (&mut b, &mut a) };
            // a client gone without a word (its Wi-Fi off) is noticed and let go
            serving.set_keep_alive(Some(Duration::from_secs(10)));
            serving.set_timeout(Some(Duration::from_secs(30)));
            serving.set_nagle_enabled(false);
            swapped = !swapped;
            TCP_OUT.clear();
            TCP_NEW.store(true, Ordering::Relaxed);
            TCP_CLIENT.store(true, Ordering::Relaxed);
        } else if !TCP_CLIENT.load(Ordering::Relaxed) && !client {
            // the listening socket failed: a moment, then listen again
            let (_, listening) = if swapped { (&mut b, &mut a) } else { (&mut a, &mut b) };
            listening.abort();
            Timer::after_secs(1).await;
        }
    }
}

/// Answers "++id" on UDP port 5025 with the `++id` line
#[embassy_executor::task]
async fn finder_task(stack: Stack<'static>, id: Str<96>) -> ! {
    let (mut rx_meta, mut tx_meta) = ([PacketMetadata::EMPTY; 2], [PacketMetadata::EMPTY; 2]);
    let (mut rx, mut tx) = ([0u8; 128], [0u8; 128]);
    let mut socket = UdpSocket::new(stack, &mut rx_meta, &mut rx, &mut tx_meta, &mut tx);
    while socket.bind(PORT).is_err() {
        Timer::after_secs(1).await;
    }
    let mut q = [0u8; 16];
    loop {
        if let Ok((n, from)) = socket.recv_from(&mut q).await {
            if (4..=8).contains(&n) && q.starts_with(b"++id") {
                let _ = socket.send_to(id.as_bytes(), from.endpoint).await;
            }
        }
    }
}

/// Answers to `<name>.local` (mDNS), and tells the network the name and address whenever the address is new.
#[embassy_executor::task]
async fn mdns_task(stack: Stack<'static>, name: Str<32>) -> ! {
    let (mut rx_meta, mut tx_meta) = ([PacketMetadata::EMPTY; 4], [PacketMetadata::EMPTY; 4]);
    let (mut rx, mut tx) = ([0u8; 1024], [0u8; 512]);
    let mut socket = UdpSocket::new(stack, &mut rx_meta, &mut rx, &mut tx_meta, &mut tx);
    while socket.bind(mdns::PORT).is_err() {
        Timer::after_secs(1).await;
    }
    let group = IpAddress::Ipv4(Ipv4Address::from(mdns::GROUP));
    let (mut q, mut out) = ([0u8; 512], [0u8; 512]);
    let (mut addr, mut announce) = (None, 0u8);
    loop {
        let now = stack.config_v4().map(|c| c.address.address().octets());
        if now != addr {
            addr = now;
            announce = if now.is_some() { 2 } else { 0 };
            if now.is_some() {
                let _ = stack.join_multicast_group(group);
            }
        }
        let Some(a) = addr else {
            Timer::after_secs(1).await;
            continue;
        };
        let host = MdnsHost { name: name.as_str(), addr: a, service: None, port: PORT };
        if announce > 0 {
            announce -= 1;
            if let Some(n) = host.announce(&mut out) {
                let _ = socket.send_to(&out[..n], IpEndpoint::new(group, mdns::PORT)).await;
            }
        }
        if let Ok(Ok((n, meta))) = with_timeout(Duration::from_secs(1), socket.recv_from(&mut q)).await {
            if let Some((m, to)) = host.reply(&q[..n], meta.endpoint.port, &mut out) {
                let back = match to {
                    To::Group => IpEndpoint::new(group, mdns::PORT),
                    To::Sender => meta.endpoint,
                };
                let _ = socket.send_to(&out[..m], back).await;
            }
        }
    }
}

// ---- The web page ----

const WEB_TASKS: usize = 3;

async fn write_all(socket: &mut TcpSocket<'_>, mut data: &[u8]) -> bool {
    while !data.is_empty() {
        match socket.write(data).await {
            Ok(k) if k > 0 => data = &data[k..],
            _ => return false,
        }
    }
    true
}

/// http://NAME.local/ is the console page; /ws a WebSocket that is a line link like the TCP socket, one at a time,
/// the newest taking the place of the last, and not trusted. A few of these tasks listen on port 80 together, so that a
/// browser fetching the page while the WebSocket is open is served.
#[embassy_executor::task(pool_size = WEB_TASKS)]
async fn web_task(stack: Stack<'static>) -> ! {
    let (mut rx, mut tx) = ([0u8; 1024], [0u8; 2048]);
    let mut head = [0u8; 768];
    loop {
        let mut socket = TcpSocket::new(stack, &mut rx, &mut tx);
        socket.set_timeout(Some(Duration::from_secs(10)));
        if socket.accept(WEB_PORT).await.is_err() {
            Timer::after_secs(1).await;
            continue;
        }
        let mut n = 0;
        let end = loop {
            match socket.read(&mut head[n..]).await {
                Ok(0) | Err(_) => break None,
                Ok(k) => {
                    n += k;
                    if let Some(e) = web::head_end(&head[..n]) {
                        break Some(e);
                    }
                    if n == head.len() {
                        break None;
                    }
                }
            }
        };
        if let Some(req) = end.and_then(|e| Request::parse(&head[..e])) {
            let mut reply = [0u8; 192];
            match (req.method, req.path, req.ws_key) {
                ("GET", "/ws", Some(key)) => {
                    let k = web::upgrade_head(key, &mut reply);
                    if write_all(&mut socket, &reply[..k]).await {
                        websocket(&mut socket).await;
                    }
                }
                ("GET", "/" | "/index.html", _) => {
                    let mut h = Str::<192>::new();
                    let _ = write!(
                        h,
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\n\
                         Cache-Control: no-cache\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        PAGE.len()
                    );
                    if write_all(&mut socket, h.as_bytes()).await {
                        write_all(&mut socket, PAGE).await;
                    }
                }
                ("GET", ..) => {
                    write_all(&mut socket, b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").await;
                }
                _ => {
                    write_all(&mut socket, b"HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                        .await;
                }
            }
        }
        socket.close();
        let _ = with_timeout(Duration::from_secs(2), socket.flush()).await;
        socket.abort();
        let _ = with_timeout(Duration::from_millis(200), socket.flush()).await;
    }
}

/// A WebSocket client, until it goes or a newer one comes.
async fn websocket(socket: &mut TcpSocket<'_>) {
    let gen = WS_GEN.fetch_add(1, Ordering::Relaxed).wrapping_add(1);
    let Some(mut newest) = WS_NEWEST.receiver() else { return };
    WS_NEWEST.sender().send(gen);
    let _ = newest.try_changed();
    socket.set_nagle_enabled(false);
    socket.set_keep_alive(Some(Duration::from_secs(10)));
    socket.set_timeout(Some(Duration::from_secs(30)));
    WS_OUT.clear();
    WS_NEW.store(true, Ordering::Relaxed);
    let mut frames = Frames::new();
    let (mut buf, mut reply) = ([0u8; 256], [0u8; 512]);
    loop {
        match select3(socket.read(&mut buf), WS_OUT.read(&mut reply), newest.changed()).await {
            Either3::First(Ok(0) | Err(_)) => return,
            Either3::First(Ok(n)) => {
                // the frames' bytes are taken out first, and sent on after: the pipe is waited on
                let (mut data, mut len) = ([0u8; 256], 0);
                let (mut pong, mut pong_len, mut close) = ([0u8; 125], None, false);
                let ok = frames.feed(&buf[..n], |e| match e {
                    Event::Data(d) => {
                        data[len..len + d.len()].copy_from_slice(d);
                        len += d.len();
                    }
                    Event::Ping(d) => {
                        pong[..d.len()].copy_from_slice(d);
                        pong_len = Some(d.len());
                    }
                    Event::Close => close = true,
                });
                let mut rest = &data[..len];
                while !rest.is_empty() {
                    let k = WS_IN.write(rest).await;
                    rest = &rest[k..];
                }
                let mut h = [0u8; 4];
                if let Some(k) = pong_len {
                    let hn = web::frame_head(0xa, k, &mut h);
                    let _ = write_all(socket, &h[..hn]).await && write_all(socket, &pong[..k]).await;
                }
                if close || !ok {
                    let hn = web::frame_head(0x8, 0, &mut h);
                    write_all(socket, &h[..hn]).await;
                    return;
                }
            }
            Either3::Second(n) => {
                let mut h = [0u8; 4];
                let hn = web::frame_head(2, n, &mut h);
                if !(write_all(socket, &h[..hn]).await && write_all(socket, &reply[..n]).await) {
                    return;
                }
            }
            Either3::Third(g) => {
                if g != gen {
                    return;
                }
            }
        }
    }
}

// ---- Bluetooth ----

/// The line protocol's service, the same as the C firmware's: Command takes a line (every write ends one) and only on
/// an encrypted link, Response sends the replies, Status is the Wi-Fi line
// The gatt macros borrow the field types where clippy would not
#[allow(clippy::needless_borrows_for_generic_args)]
mod gatt {
    // trouble-host 0.6 and its macros are on embassy-sync 0.7, the rest of the program on 0.8: the macros name
    // `embassy_sync`, which here is 0.7
    use embassy_sync_07 as embassy_sync;
    use trouble_host::prelude::*;

    #[gatt_server]
    pub struct Server {
        pub craft: CraftService,
    }

    #[gatt_service(uuid = "b72b0001-ce61-48a9-8a39-81a476335192")]
    pub struct CraftService {
        #[characteristic(uuid = "b72b0002-ce61-48a9-8a39-81a476335192", write, write_without_response)]
        pub command: heapless::Vec<u8, 244>,
        #[characteristic(uuid = "b72b0003-ce61-48a9-8a39-81a476335192", notify)]
        pub response: heapless::Vec<u8, 244>,
        #[characteristic(uuid = "b72b0005-ce61-48a9-8a39-81a476335192", read)]
        pub status: heapless::Vec<u8, 160>,
    }
}
use gatt::Server;

const SERVICE_UUID: [u8; 16] =
    [0x92, 0x51, 0x33, 0x76, 0xa4, 0x81, 0x39, 0x8a, 0xa9, 0x48, 0x61, 0xce, 0x01, 0x00, 0x2b, 0xb7];

#[embassy_executor::task]
async fn ble_task(
    bt: cyw43::bluetooth::BtDriver<'static>,
    addr: [u8; 6],
    name: &'static str,
    title: &'static str,
    host: Str<32>,
) -> ! {
    let controller: ExternalController<_, 10> = ExternalController::new(bt);
    let mut resources: HostResources<DefaultPacketPool, 1, 4> = HostResources::new();
    let stack = trouble_host::new(controller, &mut resources)
        .set_random_address(Address::random(addr))
        .set_random_generator_seed(&mut RoscRng);
    // LE Secure Connections, "just works": no display or keypad on the board. Pairing is asked for only when a trusted
    // command comes (Wi-Fi settings, BOOTSEL); the link is then encrypted with an ECDH key, so a passive listener
    // cannot read a Wi-Fi password written to it
    stack.set_io_capabilities(IoCapabilities::NoInputNoOutput);
    let Host { mut peripheral, mut runner, .. } = stack.build();
    let Ok(server) = Server::new_with_config(GapConfig::Peripheral(PeripheralConfig {
        name,
        appearance: &appearance::UNKNOWN,
    })) else {
        loop {
            Timer::after_secs(3600).await;
        }
    };

    // Advertisement: flags, the short name (the title, up to 8 characters) and the service's UUID; the whole name in
    // the scan response
    let (mut adv, mut scan) = ([0u8; 31], [0u8; 31]);
    let adv_len = AdStructure::encode_slice(
        &[
            AdStructure::Flags(LE_GENERAL_DISCOVERABLE | BR_EDR_NOT_SUPPORTED),
            AdStructure::ShortenedLocalName(&title.as_bytes()[..title.len().min(8)]),
            AdStructure::ServiceUuids128(&[SERVICE_UUID]),
        ],
        &mut adv,
    )
    .unwrap_or(0);
    let scan_len =
        AdStructure::encode_slice(&[AdStructure::CompleteLocalName(&name.as_bytes()[..name.len().min(29)])], &mut scan)
            .unwrap_or(0);

    let serve = async {
        loop {
            let Ok(advertiser) = peripheral
                .advertise(
                    &Default::default(),
                    Advertisement::ConnectableScannableUndirected { adv_data: &adv[..adv_len], scan_data: &scan[..scan_len] },
                )
                .await
            else {
                Timer::after_secs(1).await;
                continue;
            };
            set_ble(format_args!("advertising"));
            let Ok(conn) = advertiser.accept().await else { continue };
            let Ok(conn) = conn.with_attribute_server(&server) else { continue };
            // No bonds: a computer that changes its address (macOS does at a restart) would come back with a key the
            // board cannot match, and the link would never open. Each connection pairs afresh (about 4 s).
            let _ = conn.raw().set_bondable(false);
            // Not encrypted until something needs it (Wi-Fi settings, BOOTSEL): a computer asks its user to confirm
            // every pairing, and a console that only reads should not ask
            BLE_SECURE.store(false, Ordering::Relaxed);
            set_ble(format_args!("connected"));
            BLE_OUT.clear();
            BLE_NEW.store(true, Ordering::Relaxed);
            select(ble_events(&server, &conn, host.as_str()), ble_replies(&server, &conn)).await;
        }
    };
    let run = async {
        loop {
            let _ = runner.run().await;
            Timer::after_secs(1).await;
        }
    };
    join(run, serve).await;
    loop {
        Timer::after_secs(3600).await;
    }
}

/// A connection's events until it goes: lines written, Status read, pairings
async fn ble_events(server: &Server<'_>, conn: &GattConnection<'_, '_, DefaultPacketPool>, host: &str) {
    let craft = &server.craft;
    loop {
        match conn.next().await {
            GattConnectionEvent::Disconnected { reason } => {
                BLE_SECURE.store(false, Ordering::Relaxed);
                set_ble(format_args!("advertising, last link ended: {reason:?}"));
                return;
            }
            GattConnectionEvent::PairingComplete { security_level, .. } => {
                BLE_SECURE.store(security_level != SecurityLevel::NoEncryption, Ordering::Relaxed);
                set_ble(format_args!("connected, {security_level:?}"))
            }
            GattConnectionEvent::PairingFailed(e) => set_ble(format_args!("connected, pairing failed: {e:?}")),
            GattConnectionEvent::Gatt { event } => {
                let (mut line, mut len) = ([0u8; 245], 0);
                match &event {
                    GattEvent::Write(e) if e.handle() == craft.command.handle => {
                        let d = e.data();
                        len = d.len().min(244);
                        line[..len].copy_from_slice(&d[..len]);
                        // Bluetooth terminal apps send no line end: every write ends a line
                        if len > 0 && !matches!(line[len - 1], b'\n' | b'\r') {
                            line[len] = b'\n';
                            len += 1;
                        }
                    }
                    GattEvent::NotAllowed(_) => {
                        let level = conn.raw().security_level().ok();
                        let n = (BLE_REFUSED.load(Ordering::Relaxed) >> 8) + 1;
                        BLE_REFUSED.store(n << 8 | security_code(conn) as u32, Ordering::Relaxed);
                        set_ble(format_args!("connected, refused at {level:?}"));
                    }
                    GattEvent::Read(e) if e.handle() == craft.status.handle => {
                        let mut s = Str::<160>::new();
                        let _ = wifi_status(&mut s, host);
                        let v = heapless::Vec::from_slice(s.as_bytes()).unwrap_or_default();
                        let _ = server.set(&craft.status, &v);
                    }
                    _ => {}
                }
                if let Ok(reply) = event.accept() {
                    reply.send().await;
                }
                let mut rest = &line[..len];
                while !rest.is_empty() {
                    let k = BLE_IN.write(rest).await;
                    rest = &rest[k..];
                }
            }
            _ => {}
        }
    }
}

/// The code a refused request got: 0x0f no encryption, 0x05 encrypted but not authenticated
fn security_code(conn: &GattConnection<'_, '_, DefaultPacketPool>) -> u8 {
    match conn.raw().security_level() {
        Ok(SecurityLevel::NoEncryption) | Err(_) => 0x0f,
        _ => 0x05,
    }
}

/// The replies, as notifications as long as the connection's packets allow
async fn ble_replies(server: &Server<'_>, conn: &GattConnection<'_, '_, DefaultPacketPool>) {
    let mut buf = [0u8; 512];
    ASK_SECURITY.reset();
    loop {
        let n = match select(BLE_OUT.read(&mut buf), ASK_SECURITY.wait()).await {
            Either::First(n) => n,
            Either::Second(()) => {
                // A trusted command came over a plain link: the computer asks its user to accept the pairing
                if !BLE_SECURE.load(Ordering::Relaxed) {
                    match conn.raw().request_security() {
                        Ok(()) => set_ble(format_args!("connected, pairing asked")),
                        Err(e) => set_ble(format_args!("connected, pairing not asked: {e:?}")),
                    }
                }
                continue;
            }
        };
        let max = (conn.raw().att_mtu() as usize).saturating_sub(3).clamp(20, 244);
        for piece in buf[..n].chunks(max) {
            let v = heapless::Vec::from_slice(piece).unwrap_or_default();
            if server.craft.response.notify(conn, &v).await.is_err() {
                return;
            }
        }
    }
}

// ---- Start ----

#[embassy_executor::main]
async fn main(spawner: Spawner) {
    let p = embassy_rp::init(Default::default());
    // The bootloader started the watchdog; from here on it has four seconds
    let dog = RefCell::new(Watchdog::new(p.WATCHDOG));
    {
        let mut d = dog.borrow_mut();
        LAST.lock(|c| c.set([d.get_scratch(2), d.get_scratch(3)]));
        for i in 2..4 {
            d.set_scratch(i, 0);
        }
    }
    dog.borrow_mut().start(DOG);
    let feed = || dog.borrow_mut().feed(DOG);

    let mut uid = [0u8; 8];
    let mut flash: PicoFlash = Flash::new_blocking(p.FLASH);
    let _ = flash.blocking_unique_id(&mut uid);
    let flash = RefCell::new(flash);
    let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), INFO.fw, INFO.version, TARGET);
    update.start().await;
    let mut store: Option<Store<_, 192>> = Store::new(Part::new(&flash, LAYOUT.settings, &feed)).ok();
    let seal = Seal::new(&uid, "hello wifi", ChipRandom);
    let (mut blink_ms, mut network) = (0, None);
    if let Some(store) = store.as_mut() {
        blink_ms = store.get_u32("blink").await.ok().flatten().unwrap_or(0);
        if let Ok(Some(kept)) = store.get_sealed(&seal, "wifi").await {
            network = network_from(kept);
        }
        // bonds kept by 0.3.x: not used any more
        let _ = store.remove("bonds").await;
    }

    // The radio: on an SPI of its own made by a PIO, and its firmware loaded at every start
    feed();
    let fw = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0.bin"));
    let clm = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_clm.bin"));
    let nvram = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/nvram_rp2040.bin"));
    let btfw = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_btfw.bin"));
    let mut pio = Pio::new(p.PIO0, Irqs);
    let spi = radio_spi::RadioSpi::new(
        &mut pio.common,
        pio.sm0,
        2,
        pio.irq0,
        Output::new(p.PIN_25, Level::High),
        p.PIN_24,
        p.PIN_29,
        dma::Channel::new(p.DMA_CH0, Irqs),
    );
    static RADIO: StaticCell<cyw43::State> = StaticCell::new();
    STEP.store(1, Ordering::Relaxed);
    let (device, bt, mut control, runner) = cyw43::new_with_bluetooth(
        RADIO.init(cyw43::State::new()),
        Output::new(p.PIN_23, Level::Low),
        spi,
        fw,
        btfw,
        nvram,
    )
    .await;
    spawner.spawn(radio_task(runner).unwrap());
    feed();
    STEP.store(2, Ordering::Relaxed);
    control.init(clm).await;
    // Powered from USB: the radio stays awake, for answers without delay
    control.set_power_management(cyw43::PowerManagementMode::None).await;
    feed();

    static NET: StaticCell<StackResources<10>> = StaticCell::new();
    // DHCP asks again after 2 s, not 10: the first DISCOVER after a join is lost now and then (one start in ten on
    // the board tried), and the address then came 11 s after the join
    let mut dhcp = embassy_net::DhcpConfig::default();
    dhcp.retry_config.discover_timeout /= 5;
    dhcp.retry_config.initial_request_timeout /= 2;
    let (stack, net_runner) = embassy_net::new(
        device,
        embassy_net::Config::dhcpv4(dhcp),
        NET.init(StackResources::new()),
        RoscRng.next_u64(),
    );
    STEP.store(3, Ordering::Relaxed);
    spawner.spawn(net_task(net_runner).unwrap());
    spawner.spawn(wifi_task(control, stack).unwrap());
    spawner.spawn(tcp_task(stack).unwrap());
    for _ in 0..WEB_TASKS {
        spawner.spawn(web_task(stack).unwrap());
    }

    let board = Board { dog: &dog, uid, led: false, bootsel: false, update };
    let mut craft = Craft::new(INFO, board, Hello { blink_ms, store, seal, name: Str::new() });
    let mut id = Str::<96>::new();
    let _ = craft.id_line(&mut id);
    spawner.spawn(finder_task(stack, id).unwrap());
    let mut name = Str::<32>::new();
    let _ = write!(name, "{}", craft.name());
    craft.device.name = name;
    spawner.spawn(mdns_task(stack, name).unwrap());
    static BLE_NAME: StaticCell<Str<32>> = StaticCell::new();
    let ble_name: &'static Str<32> = BLE_NAME.init({
        let mut n = Str::new();
        let _ = write!(n, "{}", craft.ble_name());
        n
    });
    // a random static address of the board's own, the same at every start
    let mut addr = [0u8; 6];
    addr.copy_from_slice(&uid[2..8]);
    addr[5] |= 0xc0;
    STEP.store(4, Ordering::Relaxed);
    spawner.spawn(ble_task(bt, addr, ble_name.as_str(), INFO.title, name).unwrap());
    if let Some(n) = network {
        SSID.lock(|s| s.set(n.ssid));
        set_link(Link::Joining);
        NETWORK.signal(n);
    }

    // USB: one serial port, numbered by the board's id as `++id` gives it
    let mut serial = Str::<32>::new();
    let _ = write!(serial, "{}", craft.serial());
    let mut config = embassy_usb::Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Hardcraft");
    config.product = Some("Hardcraft hello");
    config.serial_number = Some(serial.as_str());
    config.max_power = 250;
    let (mut config_desc, mut bos_desc, mut control_buf) = ([0u8; 128], [0u8; 16], [0u8; 64]);
    let mut state = cdc_acm::State::new();
    let seen = Cell::new(false);
    let mut handler = Seen(&seen);
    let mut builder =
        Builder::new(usb::Driver::new(p.USB, Irqs), config, &mut config_desc, &mut bos_desc, &mut [], &mut control_buf);
    STEP.store(5, Ordering::Relaxed);
    builder.handler(&mut handler);
    let (mut tx, mut rx, usb_control) =
        CdcAcmClass::new(&mut builder, &mut state, PACKET as u16).split_with_control();
    let mut usb = builder.build();

    let lines = async {
        let (mut usb_in, mut tcp_in, mut ws_in) =
            (Input::<512>::new(true), Input::<512>::new(false), Input::<512>::new(false));
        // Bluetooth is trusted only once the link is encrypted (paired); before that it is taken as TCP is
        let mut ble_in = Input::<512>::new(false);
        let mut out = Out { buf: [0; 1024], len: 0 };
        let (mut bytes, mut tcp_bytes, mut ws_bytes, mut ble_bytes) = ([0u8; PACKET], [0u8; 128], [0u8; 128], [0u8; 128]);
        let mut blink_at = Instant::now();
        STEP.store(6, Ordering::Relaxed);
        loop {
            feed();
            if craft.platform.update.poll(Instant::now().as_millis() as u32) {
                Timer::after_millis(100).await;
                craft.platform.reboot();
            }
            #[cfg(feature = "rescue")]
            if seen.get() {
                dog.borrow_mut().set_scratch(0, 0);
            } else if Instant::now().as_secs() >= 15 {
                leave(LAST_NO_USB);
            }
            // Twice a second at least, whatever the blink period: the watchdog is fed here
            let idle = Instant::now() + Duration::from_millis(500);
            let wake = if craft.device.blink_ms > 0 { blink_at.min(idle) } else { idle };
            let (mut to_tcp, mut to_ws, mut to_ble) = (false, false, false);
            match select4(
                rx.read_packet(&mut bytes),
                select3(TCP_IN.read(&mut tcp_bytes), WS_IN.read(&mut ws_bytes), BLE_IN.read(&mut ble_bytes)),
                Timer::at(wake),
                usb_control.control_changed(),
            )
            .await
            {
                Either4::First(Ok(n)) => {
                    for &c in &bytes[..n] {
                        craft.feed(&mut usb_in, c, &mut out).await;
                    }
                }
                Either4::First(Err(_)) => Timer::after_millis(100).await,
                Either4::Second(Either3::Third(n)) => {
                    if BLE_NEW.swap(false, Ordering::Relaxed) {
                        ble_in = Input::new(false);
                    }
                    ble_in.set_trusted(BLE_SECURE.load(Ordering::Relaxed));
                    FROM_BLE.store(true, Ordering::Relaxed);
                    for &c in &ble_bytes[..n] {
                        craft.feed(&mut ble_in, c, &mut out).await;
                    }
                    FROM_BLE.store(false, Ordering::Relaxed);
                    to_ble = true;
                }
                Either4::Second(Either3::Second(n)) => {
                    if WS_NEW.swap(false, Ordering::Relaxed) {
                        ws_in = Input::new(false);
                    }
                    for &c in &ws_bytes[..n] {
                        craft.feed(&mut ws_in, c, &mut out).await;
                    }
                    to_ws = true;
                }
                Either4::Second(Either3::First(n)) => {
                    if TCP_NEW.swap(false, Ordering::Relaxed) {
                        tcp_in = Input::new(false);
                    }
                    for &c in &tcp_bytes[..n] {
                        craft.feed(&mut tcp_in, c, &mut out).await;
                    }
                    to_tcp = true;
                }
                Either4::Third(()) => {}
                Either4::Fourth(()) => {
                    if rx.line_coding().data_rate() == BOOTSEL_BAUD {
                        leave(LAST_BAUD);
                    }
                }
            }
            if craft.device.blink_ms > 0 && Instant::now() >= blink_at {
                let on = craft.platform.led_state();
                craft.platform.led(!on);
                blink_at = Instant::now() + Duration::from_millis(craft.device.blink_ms as u64);
            }
            if out.len > 0 && to_ble {
                let _ = with_timeout(Duration::from_millis(500), BLE_OUT.write_all(&out.buf[..out.len])).await;
                out.len = 0;
            } else if out.len > 0 && to_ws {
                let _ = with_timeout(Duration::from_millis(500), WS_OUT.write_all(&out.buf[..out.len])).await;
                out.len = 0;
            } else if out.len > 0 && to_tcp {
                // what the client does not take within half a second is dropped
                let _ = with_timeout(Duration::from_millis(500), TCP_OUT.write_all(&out.buf[..out.len])).await;
                out.len = 0;
            } else if out.len > 0 {
                let _ = with_timeout(Duration::from_millis(500), async {
                    for packet in out.buf[..out.len].chunks(PACKET) {
                        let _ = tx.write_packet(packet).await;
                    }
                    if out.len.is_multiple_of(PACKET) {
                        let _ = tx.write_packet(&[]).await;
                    }
                })
                .await;
                out.len = 0;
            }
            if craft.platform.bootsel {
                Timer::after_millis(100).await;
                leave(LAST_ASKED);
            }
        }
    };
    join(usb.run(), lines).await;
}

/// A panic restarts the program; only the third in a row, start after start, goes to BOOTSEL, where a program that
/// cannot start can be put right. A radio that did not answer while its firmware was loaded (once in 200 restarts on
/// the board tried, at 0.8 s) starts at the next go.
const PANICS_TO_BOOTSEL: u32 = 3;

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    // not where: reading the panic's place keeps every panic's file name and message in the flash, 35 kB
    let [before, _] = LAST.lock(|c| c.get());
    // in a row: the start before ended in a panic too, not one that went to BOOTSEL already, and this one has not
    // run a minute
    let before_n = (before >> 8) & 0xff;
    let n = match before & 0xffff_0000 {
        LAST_PANIC if before_n < PANICS_TO_BOOTSEL && Instant::now().as_secs() < 60 => before_n + 1,
        _ => 1,
    };
    last_words(LAST_PANIC | n.min(0xff) << 8);
    #[cfg(feature = "rescue")]
    if n >= PANICS_TO_BOOTSEL {
        rom_data::reset_to_usb_boot(0, 0);
    }
    // The watchdog's reset, as `++rst`: the whole chip, USB too, so the computer sees the device go and come back
    // (the processor's own reset left USB as it was, and the port came back after 9 s, not 3)
    // SAFETY: the watchdog's CTRL at 0x4005_8000, bit 31 TRIGGER; the program ends here
    unsafe {
        let ctrl = 0x4005_8000 as *mut u32;
        core::ptr::write_volatile(ctrl, core::ptr::read_volatile(ctrl) | 1 << 31);
    }
    cortex_m::peripheral::SCB::sys_reset();
}
