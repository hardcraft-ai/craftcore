// SPDX-License-Identifier: Apache-2.0
//! craftcore: what every Hardcraft device has in common, for firmware written in Rust.
//!
//! The same line protocol as the C craftcore (`common/`): lines end in CR or LF, ESC makes the next byte literal, and
//! a line that starts with `++` is a command. craftcore answers `++id`, `++ver`, `++fw`, `++led`, `++up`, `++rst` and
//! `++help` itself, hands the platform its own commands, and gives every other command, and every line that is not a
//! command, to the device. A host that talks to a C craftcore device talks to this one the same way.
//!
//! The crate has no dependencies and no `unsafe`, and does not allocate. Handlers are `async`: one that needs time (a
//! radio packet, a measurement) waits for it and then answers, and the firmware's executor runs the rest meanwhile.
//! A firmware gives the crate three things:
//!
//! - a [`Platform`]: the chip's unique id, restart, the LED, firmware update;
//! - a [`Device`]: the commands and lines of its own;
//! - for each link (a UART, USB, a socket) an [`Input`], and a [`Sink`] the replies go to.
//!
//! ```
//! use craftcore::{Craft, Device, Info, Input, Platform, Reply, Sink};
//! use core::fmt::Write;
//!
//! struct Board;
//! impl Platform for Board {
//!     fn uid(&self, out: &mut [u8; 16]) -> usize { out[..4].copy_from_slice(&[1, 2, 3, 4]); 4 }
//!     fn reboot(&mut self) {}
//! }
//! struct Hello;
//! impl Device for Hello {
//!     async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
//!         let _ = writeln!(reply, "hello, {}", core::str::from_utf8(data).unwrap_or("?"));
//!     }
//! }
//! struct Out(Vec<u8>);
//! impl Sink for Out { fn out(&mut self, data: &[u8]) { self.0.extend_from_slice(data) } }
//!
//! let info = Info { name: "hello", title: "Hello", what: "Hello device", fw: "fw-rust", version: "0.1.0" };
//! let mut craft = Craft::new(info, Board, Hello);
//! let (mut input, mut out) = (Input::<512>::new(true), Out(Vec::new()));
//! # fn block_on<F: core::future::Future>(f: F) -> F::Output {
//! #     let mut f = core::pin::pin!(f);
//! #     let mut cx = core::task::Context::from_waker(core::task::Waker::noop());
//! #     loop { if let core::task::Poll::Ready(v) = f.as_mut().poll(&mut cx) { return v; } }
//! # }
//! # block_on(async {
//! for &c in b"++id\nworld\n" { craft.feed(&mut input, c, &mut out).await; }
//! # });
//! assert_eq!(String::from_utf8(out.0).unwrap(), "hello-34a87d, serial 01020304, fw-rust 0.1.0\nhello, world\n");
//! ```
#![no_std]
#![forbid(unsafe_code)]
// the traits are for one firmware's own types on its own executor: no promise that their futures are Send
#![allow(async_fn_in_trait)]

#[cfg(test)]
extern crate std;

mod delta;
pub mod fw;
pub mod mdns;
pub mod web;
mod sha256;
mod text;

use core::fmt::{self, Write};

pub use sha256::Sha256;
pub use text::Str;

/// Where the replies to a link go. It does not wait: a firmware keeps what it is given and sends it when the line has
/// been handled.
pub trait Sink {
    fn out(&mut self, data: &[u8]);
}

/// The reply to the line being handled: bytes with [`Reply::out`], text with `write!`.
pub struct Reply<'a> {
    sink: &'a mut dyn Sink,
    trusted: bool,
}

impl Reply<'_> {
    pub fn out(&mut self, data: &[u8]) {
        self.sink.out(data);
    }

    pub fn text(&mut self, s: &str) {
        self.sink.out(s.as_bytes());
    }

    /// A number and a line end, as the answer to a question.
    pub fn int(&mut self, v: i32) {
        let _ = writeln!(self, "{v}");
    }

    /// True if the line came over a link that may change the device itself (USB, a paired Bluetooth link). A socket
    /// anyone on the network can open is not trusted.
    pub fn trusted(&self) -> bool {
        self.trusted
    }
}

impl Write for Reply<'_> {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        self.sink.out(s.as_bytes());
        Ok(())
    }
}

/// What the device is called.
#[derive(Clone, Copy)]
pub struct Info {
    /// Lower case, for names on the network: "buscraft" gives buscraft-xxxxxx
    pub name: &'static str,
    /// For the Bluetooth name, at most 8 characters: "BusCraft" gives BusCraft-xxxxxx
    pub title: &'static str,
    /// The first words of the `++ver` line: "BusCraft GPIB adapter"
    pub what: &'static str,
    /// The platform, as `++ver`, `++id` and `++fw` name it: "fw-rust-stm32wl"
    pub fw: &'static str,
    pub version: &'static str,
}

/// What craftcore asks of the chip and the board.
pub trait Platform {
    /// The chip's unique id as bytes, at most 16 of them: returns how many. The serial number is their hex digits, the
    /// six digits of the name a hash of them.
    fn uid(&self, out: &mut [u8; 16]) -> usize;
    /// Restarts the chip (`++rst`).
    fn reboot(&mut self);
    /// The board's own LED (`++led`); nothing on a board without one.
    fn led(&mut self, _on: bool) {}
    fn led_state(&self) -> bool {
        false
    }
    /// Milliseconds since the start (`++up`), wrapping at 2^32: a test sees from it that a restart happened, also
    /// where the serial port stays (a debugger's), and a long run that the device did not restart on its own.
    fn ms(&self) -> Option<u32> {
        None
    }
    /// A command of the platform's own, without its `++`: true if it was one. Asked before the device.
    async fn command(&mut self, _line: &str, _reply: &mut Reply<'_>) -> bool {
        false
    }
    /// Those commands for `++help`, between craftcore's and the device's: "++wifi [ssid password | off]  "
    fn help(&self) -> &str {
        ""
    }
    /// `++fw`: the firmware update, or what stands for it on this platform.
    async fn fw(&mut self, _args: Option<&str>, reply: &mut Reply<'_>) {
        reply.text("no firmware update on this platform\n");
    }
}

/// The device's own part.
pub trait Device {
    /// A command craftcore does not know, without its `++`. False if the device does not know it either.
    async fn command(&mut self, _line: &str, _reply: &mut Reply<'_>) -> bool {
        false
    }
    /// A line that is not a command: its bytes, ESC already resolved.
    async fn line(&mut self, _data: &[u8], _reply: &mut Reply<'_>) {}
    /// The device's own commands for `++help`: text ending in "\n", or nothing.
    fn help(&self) -> &str {
        ""
    }
}

/// One input stream of the line protocol: a line of at most `N - 1` bytes (the rest of a longer one is dropped).
pub struct Input<const N: usize = 512> {
    line: [u8; N],
    len: usize,
    escape: bool,
    trusted: bool,
}

impl<const N: usize> Input<N> {
    pub const fn new(trusted: bool) -> Self {
        Self { line: [0; N], len: 0, escape: false, trusted }
    }

    /// Trust a link that became trusted while open, or stopped being (a Bluetooth link encrypted after it opened).
    pub fn set_trusted(&mut self, trusted: bool) {
        self.trusted = trusted;
    }
}

/// craftcore itself: the platform, the device and the device's names.
pub struct Craft<P, D> {
    pub info: Info,
    pub platform: P,
    pub device: D,
    name: Str<32>,
    ble_name: Str<32>,
    serial: Str<32>,
}

impl<P: Platform, D: Device> Craft<P, D> {
    pub fn new(info: Info, platform: P, device: D) -> Self {
        let mut b = [0u8; 16];
        let n = platform.uid(&mut b).min(16);
        let uid = &b[..n];
        let mut serial = Str::new();
        for byte in uid {
            let _ = write!(serial, "{byte:02X}");
        }
        // FNV-1a over all the bytes: boards of one batch differ in only a few of them
        let digits = uid.iter().fold(2166136261u32, |h, &x| (h ^ x as u32).wrapping_mul(16777619)) & 0xff_ffff;
        let (mut name, mut ble_name) = (Str::new(), Str::new());
        let _ = write!(name, "{}-{digits:06x}", text::head(info.name, 20));
        let _ = write!(ble_name, "{}-{digits:06x}", text::head(info.title, 20));
        Self { info, platform, device, name, ble_name, serial }
    }

    /// `<name>-xxxxxx`, e.g. "buscraft-1a2b3c": six hex digits hashed from the chip's unique id. Host and mDNS name.
    pub fn name(&self) -> &str {
        self.name.as_str()
    }

    /// `<Title>-xxxxxx`, the same digits: the Bluetooth name.
    pub fn ble_name(&self) -> &str {
        self.ble_name.as_str()
    }

    /// The chip's unique id in hex digits.
    pub fn serial(&self) -> &str {
        self.serial.as_str()
    }

    /// The reply to `++id` and to a discovery query: `<name>-xxxxxx, serial <hex>, <fw> <version>\n`.
    pub fn id_line(&self, to: &mut impl Write) -> fmt::Result {
        writeln!(to, "{}, serial {}, {} {}", self.name(), self.serial(), self.info.fw, self.info.version)
    }

    /// One byte from a link. When it ends a line, the line is handled and its replies go to `sink`; the future ends
    /// when the handler has.
    pub async fn feed<const N: usize>(&mut self, input: &mut Input<N>, c: u8, sink: &mut dyn Sink) {
        if input.escape {
            input.escape = false;
        } else if c == 27 {
            input.escape = true;
            return;
        } else if c == b'\r' || c == b'\n' {
            let line = &input.line[..input.len];
            let mut reply = Reply { sink, trusted: input.trusted };
            if line.starts_with(b"++") {
                self.command(&line[2..], &mut reply).await;
            } else if !line.is_empty() {
                self.device.line(line, &mut reply).await;
            }
            input.line[..input.len].fill(0); // the line may have carried a password
            input.len = 0;
            return;
        }
        if input.len < N - 1 {
            input.line[input.len] = c;
            input.len += 1;
        }
    }

    async fn command(&mut self, line: &[u8], reply: &mut Reply<'_>) {
        // A command is text: it ends at a zero byte, and one that is not UTF-8 is no command of anybody's
        let line = &line[..line.iter().position(|&c| c == 0).unwrap_or(line.len())];
        let Ok(line) = core::str::from_utf8(line) else {
            reply.text(UNKNOWN);
            return;
        };
        if is_cmd(line, "id").is_some() {
            let _ = self.id_line(reply);
        } else if is_cmd(line, "ver").is_some() {
            let _ = writeln!(reply, "{}, {} {}", self.info.what, self.info.fw, self.info.version);
        } else if let Some(a) = is_cmd(line, "fw") {
            self.platform.fw(a, reply).await;
        } else if is_cmd(line, "up").is_some() {
            match self.platform.ms() {
                Some(ms) => {
                    let _ = writeln!(reply, "{ms} ms");
                }
                None => reply.text("error: no clock on this platform\n"),
            }
        } else if is_cmd(line, "rst").is_some() {
            self.platform.reboot();
        } else if let Some(a) = is_cmd(line, "led") {
            match a {
                Some(a) => self.platform.led(atoi(a) != 0),
                None => reply.int(self.platform.led_state() as i32),
            }
        } else if is_cmd(line, "help").is_some() {
            reply.text("++id (name on the network, serial number)  ++ver  ++fw (firmware update state)  ");
            reply.text(self.platform.help());
            reply.text("++led [0|1]  ++up (ms since the start)  ++rst  ++help\n");
            reply.text(self.device.help());
        } else if self.platform.command(line, reply).await {
        } else if self.device.command(line, reply).await {
        } else if is_cmd(line, "log").is_some() {
            reply.text("no log on this board\n");
        } else {
            reply.text(UNKNOWN);
        }
    }
}

const UNKNOWN: &str = "error: unknown command, ++help lists them\n";

/// Does `line` start with the word `name`? `Some(what follows it)`, which is `None` when nothing does.
///
/// ```
/// use craftcore::is_cmd;
/// assert_eq!(is_cmd("blink 200", "blink"), Some(Some("200")));
/// assert_eq!(is_cmd("blink", "blink"), Some(None));
/// assert_eq!(is_cmd("blinker", "blink"), None);
/// ```
pub fn is_cmd<'a>(line: &'a str, name: &str) -> Option<Option<&'a str>> {
    let rest = line.strip_prefix(name)?;
    if !rest.is_empty() && !rest.starts_with(' ') {
        return None;
    }
    let arg = rest.trim_start_matches(' ');
    Some(if arg.is_empty() { None } else { Some(arg) })
}

/// The number a text starts with, as C's atoi reads it: blanks, a sign, digits; 0 when there are none.
///
/// ```
/// assert_eq!(craftcore::atoi("  -12ms"), -12);
/// assert_eq!(craftcore::atoi("on"), 0);
/// ```
pub fn atoi(s: &str) -> i32 {
    let s = s.trim_start_matches([' ', '\t', '\n', '\r', '\x0b', '\x0c']);
    let (neg, digits) = match s.as_bytes().first() {
        Some(b'-') => (true, &s[1..]),
        Some(b'+') => (false, &s[1..]),
        _ => (false, s),
    };
    let mut v: i32 = 0;
    for c in digits.bytes().take_while(u8::is_ascii_digit) {
        v = v.wrapping_mul(10).wrapping_add((c - b'0') as i32);
    }
    if neg { v.wrapping_neg() } else { v }
}
