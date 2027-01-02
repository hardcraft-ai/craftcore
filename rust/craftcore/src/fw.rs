// SPDX-License-Identifier: Apache-2.0
//! Firmware update over the line protocol: `++fw`, as the C craftcore answers it on a Pico.
//!
//! A board has two places for a program, **slot A** it runs from and **slot B** a new one is received into, and a
//! bootloader that exchanges them. The host sends the image in pieces (`++fw begin`, `data`, `end`); it is read back
//! from slot B and its SHA-256 compared before anything else happens. `++fw install` asks the bootloader for the
//! exchange and restarts. The new program then runs **on trial**: `++fw confirm` keeps it, and a restart before that,
//! or five minutes without it, brings the previous program back.
//!
//! A host that knows the program in slot A sends only what changes: `++fw base` says which program that is, and after
//! `++fw delta` what comes in `data` is the difference from it. What is made of it is checked as any image is.
//!
//! This module is the protocol and the checking. The flash and the bootloader are the platform's, behind [`Slots`].
//! A firmware keeps one [`Update`], hands it `++fw` from [`Platform::fw`](crate::Platform::fw), and calls
//! [`Update::poll`] from its loop.

use core::fmt::Write;

use crate::delta::{Delta, Piece};
use crate::text::head;
use crate::{Reply, Sha256, Str};

/// Bytes [`Slots::write`] takes at a time.
pub const BLOCK: usize = 256;
/// An unconfirmed program is given this long before the previous one comes back.
pub const TRIAL_MS: u32 = 300_000;

/// Written for one line of a difference at most: a reply comes in time, whatever is copied.
const DELTA_ROOM: u32 = 8192;

const MANIFEST_MAGIC: u32 = 0x464d_4342; // "BCMF"
const FILE_MAGIC: &[u8; 4] = b"BCFW";

/// CRC-32 as zlib counts it.
///
/// ```
/// assert_eq!(craftcore::fw::crc32(b"123456789"), 0xcbf43926);
/// ```
pub fn crc32(data: &[u8]) -> u32 {
    let mut c = 0xffff_ffffu32;
    for &b in data {
        c ^= b as u32;
        for _ in 0..8 {
            c = (c >> 1) ^ (0xedb8_8320 & 0u32.wrapping_sub(c & 1));
        }
    }
    !c
}

/// What a slot holds: kept in the block after the image, written when the image has been checked.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Manifest {
    /// Bytes of image at the start of the slot
    pub size: u32,
    pub sha256: [u8; 32],
    /// Zero padded, at most 23 characters
    pub version: [u8; 24],
    /// The board the image was built for, zero padded
    pub target: [u8; 16],
}

impl Manifest {
    /// Bytes of a manifest in flash.
    pub const SIZE: usize = 84;

    pub fn new(size: u32, sha256: [u8; 32], version: &str, target: &str) -> Self {
        Self { size, sha256, version: field(head(version, 23)), target: field(head(target, 15)) }
    }

    pub fn version(&self) -> &str {
        text(&self.version)
    }

    pub fn target(&self) -> &str {
        text(&self.target)
    }

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut b = [0; Self::SIZE];
        b[0..4].copy_from_slice(&MANIFEST_MAGIC.to_le_bytes());
        b[4..8].copy_from_slice(&self.size.to_le_bytes());
        b[8..40].copy_from_slice(&self.sha256);
        b[40..64].copy_from_slice(&self.version);
        b[64..80].copy_from_slice(&self.target);
        let crc = crc32(&b[..80]);
        b[80..].copy_from_slice(&crc.to_le_bytes());
        b
    }

    /// The manifest these bytes start with, if they are one.
    pub fn from_bytes(b: &[u8]) -> Option<Self> {
        let b = b.get(..Self::SIZE)?;
        if b[0..4] != MANIFEST_MAGIC.to_le_bytes() || b[80..] != crc32(&b[..80]).to_le_bytes() {
            return None;
        }
        let size = u32::from_le_bytes([b[4], b[5], b[6], b[7]]);
        let mut m = Self { size, sha256: [0; 32], version: [0; 24], target: [0; 16] };
        m.sha256.copy_from_slice(&b[8..40]);
        m.version.copy_from_slice(&b[40..64]);
        m.target.copy_from_slice(&b[64..80]);
        Some(m)
    }

    /// The 96 bytes an update file (`.fw`) starts with, before the image itself: what the host reads the arguments
    /// of `++fw begin` from.
    pub fn file_header(&self) -> [u8; 96] {
        let mut b = [0; 96];
        b[0..4].copy_from_slice(FILE_MAGIC);
        b[4..8].copy_from_slice(&96u32.to_le_bytes());
        b[8..12].copy_from_slice(&self.size.to_le_bytes());
        b[12..44].copy_from_slice(&self.sha256);
        b[44..68].copy_from_slice(&self.version);
        b[68..84].copy_from_slice(&self.target);
        let crc = crc32(&b[..84]);
        b[84..88].copy_from_slice(&crc.to_le_bytes());
        b
    }
}

fn field<const N: usize>(s: &str) -> [u8; N] {
    let mut b = [0; N];
    let s = head(s, N);
    b[..s.len()].copy_from_slice(s.as_bytes());
    b
}

fn text(b: &[u8]) -> &str {
    let b = &b[..b.iter().position(|&c| c == 0).unwrap_or(b.len())];
    core::str::from_utf8(b).unwrap_or("")
}

/// One of the two places for a program.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Slot {
    /// The program that runs
    A,
    /// Staging: a new image is received here, and after an update it holds the previous one
    B,
}

/// What the bootloader did at the last start.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum State {
    /// Started the program in slot A as it was
    Normal,
    /// Exchanged the slots: the program that runs is new and not confirmed yet
    Trial,
    /// Brought the previous program back, because the new one was not confirmed
    Reverted,
}

/// The flash did not take it.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Fault;

/// The two slots and the bootloader: what a platform brings for firmware update.
pub trait Slots {
    /// The most bytes an image may have: a whole number of the flash's erase units. The slot is one [`BLOCK`] longer
    /// than this, for the manifest.
    fn room(&self) -> u32;
    /// The bootloader's version; empty on a board without one, where nothing is received.
    fn boot(&mut self) -> Str<16>;
    async fn state(&mut self) -> Result<State, Fault>;
    /// Bytes of a slot. While a slot is checked this is called for every [`BLOCK`] of it, a hundred kilobytes at a
    /// stretch: the place to feed a watchdog.
    async fn read(&mut self, slot: Slot, offset: u32, buf: &mut [u8]) -> Result<(), Fault>;
    /// One block into slot B, at a multiple of [`BLOCK`]. A block that starts an erase unit of the flash erases the
    /// unit first. An image comes in rising order from 0; the manifest goes to [`Slots::room`]. Slot A is read between
    /// the blocks when the image comes as a difference.
    async fn write(&mut self, offset: u32, block: &[u8; BLOCK]) -> Result<(), Fault>;
    /// Asks the bootloader to exchange the slots at the next start.
    async fn install(&mut self) -> Result<(), Fault>;
    /// The program on trial stays.
    async fn confirm(&mut self) -> Result<(), Fault>;
}

/// A difference from the program in slot A, being received.
struct Patch {
    /// Bytes of the difference, and how many of them are done with
    size: u32,
    taken: u32,
    delta: Delta,
}

/// The `++fw` commands on top of a platform's [`Slots`].
pub struct Update<S> {
    pub slots: S,
    fw: &'static str,
    version: &'static str,
    target: &'static str,
    state: State,
    confirmed: bool,
    receiving: bool,
    staged: bool,
    size: u32,
    received: u32,
    /// None: the image itself is received
    patch: Option<Patch>,
    sha256: [u8; 32],
    rx_version: Str<24>,
    block: [u8; BLOCK],
    now: u32,
    restart_at: Option<u32>,
}

impl<S: Slots> Update<S> {
    /// `fw` and `version` as in [`Info`](crate::Info); `target` is the board's name, which an image must be built
    /// for: "lora_e5_mini".
    pub fn new(slots: S, fw: &'static str, version: &'static str, target: &'static str) -> Self {
        Self {
            slots,
            fw,
            version,
            target,
            state: State::Normal,
            confirmed: false,
            receiving: false,
            staged: false,
            size: 0,
            received: 0,
            patch: None,
            sha256: [0; 32],
            rx_version: Str::new(),
            block: [0xff; BLOCK],
            now: 0,
            restart_at: None,
        }
    }

    /// Asks the bootloader what it did: once, when the firmware starts.
    pub async fn start(&mut self) {
        self.state = self.slots.state().await.unwrap_or(State::Normal);
    }

    /// True while the program that runs is new and nobody has confirmed it.
    pub fn on_trial(&self) -> bool {
        self.state == State::Trial && !self.confirmed
    }

    /// From the firmware's loop, with the milliseconds since it started. True when the chip must restart now: an
    /// installation was asked for, or a trial ran out and the previous program is to come back.
    pub fn poll(&mut self, now_ms: u32) -> bool {
        self.now = now_ms;
        match self.restart_at {
            Some(at) => now_ms.wrapping_sub(at) < 0x8000_0000,
            None => self.on_trial() && now_ms > TRIAL_MS,
        }
    }

    /// `++fw …`: `args` is what follows the "fw".
    pub async fn command(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        let mut rest = args;
        let cmd = match word(&mut rest, 11) {
            None | Some("status") => return self.status(reply).await,
            Some("verify") => return self.verify(reply).await,
            Some(cmd) => cmd,
        };
        if !reply.trusted() {
            reply.text("error: firmware can only be changed over USB or Bluetooth\n");
            return;
        }
        match cmd {
            "base" => self.base(reply).await,
            "begin" => self.begin(rest, reply).await,
            "delta" => self.delta(rest, reply).await,
            "data" => self.data(rest, reply).await,
            "end" => self.end(reply).await,
            "install" => {
                if self.restart_at.is_some() {
                    reply.text("ok restarting\n"); // asked again after a lost reply
                } else if self.receiving || !self.staged {
                    reply.text("error: fw nothing staged\n");
                } else if self.slots.install().await.is_err() {
                    reply.text(FLASH);
                } else {
                    reply.text("ok restarting\n");
                    self.restart_at = Some(self.now.wrapping_add(300)); // time for the reply to leave
                }
            }
            "confirm" => {
                if self.on_trial() {
                    if self.slots.confirm().await.is_err() {
                        reply.text(FLASH);
                        return;
                    }
                    self.confirmed = true;
                }
                reply.text("ok confirmed\n");
            }
            _ => reply.text("error: fw status | verify | base | begin | delta | data | end | install | confirm\n"),
        }
    }

    async fn status(&mut self, reply: &mut Reply<'_>) {
        let boot = self.slots.boot();
        let state = match self.state {
            State::Trial if self.confirmed => "confirmed",
            State::Trial => "trial",
            State::Reverted => "reverted",
            State::Normal => "normal",
        };
        let boot = if boot.is_empty() { "none" } else { boot.as_str() };
        let _ = write!(reply, "{} {} ({}), boot {boot}, {state}", self.fw, self.version, self.target);
        if self.on_trial() {
            let _ = write!(reply, " {} s left", TRIAL_MS.saturating_sub(self.now) / 1000);
        }
        let _ = if self.receiving {
            writeln!(reply, ", receiving {}/{}", self.received, self.size)
        } else if let Some(m) = self.manifest(Slot::B).await {
            writeln!(reply, ", slot B: {} ({})", m.version(), m.target())
        } else {
            writeln!(reply, ", slot B: empty")
        };
    }

    /// Checks both slots against their manifests: "A ok 0.3.0, B ok 0.2.9"
    async fn verify(&mut self, reply: &mut Reply<'_>) {
        for slot in [Slot::A, Slot::B] {
            let name = if slot == Slot::A { "A" } else { ", B" };
            let _ = match self.manifest(slot).await {
                None => write!(reply, "{name} no manifest"),
                Some(m) if self.matches(slot, m.size, &m.sha256).await => write!(reply, "{name} ok {}", m.version()),
                Some(m) => write!(reply, "{name} DAMAGED {}", m.version()),
            };
        }
        reply.text("\n");
    }

    async fn begin(&mut self, mut rest: Option<&str>, reply: &mut Reply<'_>) {
        let size = word(&mut rest, 11);
        let sha = word(&mut rest, 64);
        let target = word(&mut rest, 16);
        let version = word(&mut rest, 23);
        let (Some(size), Some(sha), Some(target), Some(version)) = (size, sha, target, version) else {
            reply.text(BEGIN);
            return;
        };
        if sha.len() != 64 {
            reply.text(BEGIN);
            return;
        }
        if self.slots.boot().is_empty() {
            reply.text("error: fw this board has no update bootloader, write the full image with a debug probe\n");
            return;
        }
        if self.on_trial() {
            reply.text("error: fw the running image is on trial, confirm it first\n");
            return;
        }
        if target != self.target {
            let _ = writeln!(reply, "error: fw image is for another board, this is {}", self.target);
            return;
        }
        let size = number(size);
        if size == 0 || size > self.slots.room() as u64 {
            reply.text("error: fw image does not fit\n");
            return;
        }
        let mut sum = [0; 32];
        for (byte, pair) in sum.iter_mut().zip(sha.as_bytes().chunks_exact(2)) {
            let (Some(h), Some(l)) = ((pair[0] as char).to_digit(16), (pair[1] as char).to_digit(16)) else {
                reply.text("error: fw bad sha256\n");
                return;
            };
            *byte = (h << 4 | l) as u8;
        }
        // The manifest of slot B goes first, so that a half received image is never taken for a whole one
        self.receiving = false;
        self.staged = false;
        if self.slots.write(self.slots.room(), &[0xff; BLOCK]).await.is_err() {
            reply.text(FLASH);
            return;
        }
        self.size = size as u32;
        self.received = 0;
        self.patch = None;
        self.sha256 = sum;
        self.rx_version.clear();
        let _ = self.rx_version.write_str(version);
        self.receiving = true;
        reply.text("ok 0\n");
    }

    /// The program in slot A, as a difference is made from it. Only when it is what its manifest says: one written
    /// with a probe since the last update is not, and the host then sends the whole image.
    async fn base(&mut self, reply: &mut Reply<'_>) {
        let Some(m) = self.manifest(Slot::A).await else {
            reply.text(NO_MANIFEST);
            return;
        };
        if !self.matches(Slot::A, m.size, &m.sha256).await {
            reply.text("error: fw slot A is not what its manifest says\n");
            return;
        }
        let _ = write!(reply, "ok {} ", m.size);
        for b in m.sha256 {
            let _ = write!(reply, "{b:02x}");
        }
        reply.text("\n");
    }

    /// Between begin and the first data: what comes is a difference of so many bytes, and the offsets are in it
    async fn delta(&mut self, mut rest: Option<&str>, reply: &mut Reply<'_>) {
        let size = word(&mut rest, 11).map_or(0, number);
        let Some(size) = u32::try_from(size).ok().filter(|&n| n != 0) else {
            reply.text("error: fw delta <bytes>\n");
            return;
        };
        if !self.receiving || self.received != 0 || self.patch.as_ref().is_some_and(|p| p.taken != 0) {
            reply.text("error: fw begin first\n");
            return;
        }
        let Some(old) = self.manifest(Slot::A).await else {
            reply.text(NO_MANIFEST);
            return;
        };
        self.patch = Some(Patch { size, taken: 0, delta: Delta::new(self.size, old.size) });
        reply.text("ok 0\n");
    }

    async fn data(&mut self, mut rest: Option<&str>, reply: &mut Reply<'_>) {
        let offset = word(&mut rest, 11);
        let (true, Some(offset), Some(data)) = (self.receiving, offset, rest) else {
            reply.text("error: fw begin first\n");
            return;
        };
        let mut chunk = [0u8; 384];
        let n = base64(data.trim_start_matches(' '), &mut chunk).unwrap_or(0);
        let (got, all) = self.patch.as_ref().map_or((self.received, self.size), |p| (p.taken, p.size));
        if n == 0 || number(offset) != got as u64 || n as u64 > (all - got) as u64 {
            let _ = writeln!(reply, "error: fw expected {got}"); // the sender continues from here
            return;
        }
        let done = match self.patch.take() {
            // It may take less than it was given, or nothing, while it copies: the sender goes on from the reply
            Some(mut patch) => {
                let done = self.apply(&mut patch, &chunk[..n]).await;
                self.patch = Some(patch);
                done
            }
            None => self.take(&chunk[..n]).await.map(|()| self.received).map_err(|Fault| FLASH),
        };
        match done {
            Ok(got) => {
                let _ = writeln!(reply, "ok {got}");
            }
            Err(why) => {
                self.receiving = false;
                reply.text(why);
            }
        }
    }

    /// The difference's next bytes: how many of it are done with after them.
    async fn apply(&mut self, patch: &mut Patch, input: &[u8]) -> Result<u32, &'static str> {
        let mut turn = patch.delta.turn(input, DELTA_ROOM);
        let mut b = [0; 64];
        while let Some(piece) = patch.delta.next(&mut turn, b.len()).map_err(|_| UNFIT)? {
            let n = match piece {
                Piece::Byte(byte) => {
                    b[0] = byte;
                    1
                }
                Piece::Copy { from, len } => {
                    self.slots.read(Slot::A, from, &mut b[..len]).await.map_err(|Fault| FLASH)?;
                    len
                }
            };
            self.take(&b[..n]).await.map_err(|Fault| FLASH)?;
        }
        patch.taken += turn.taken();
        if patch.delta.whole() && patch.taken != patch.size {
            return Err(UNFIT); // the program is whole and the difference goes on
        }
        Ok(patch.taken)
    }

    /// The image's next bytes: into slot B, a block at a time.
    async fn take(&mut self, data: &[u8]) -> Result<(), Fault> {
        for &byte in data {
            self.block[self.received as usize % BLOCK] = byte;
            self.received += 1;
            if self.received as usize % BLOCK == 0 || self.received == self.size {
                let start = (self.received - 1) / BLOCK as u32 * BLOCK as u32;
                self.block[(self.received - start) as usize..].fill(0xff);
                self.slots.write(start, &self.block).await?;
            }
        }
        Ok(())
    }

    async fn end(&mut self, reply: &mut Reply<'_>) {
        if !self.receiving {
            // asked again after a lost reply: the answer is the same
            let whole = self.manifest(Slot::B).await.is_some_and(|m| self.size != 0 && m.sha256 == self.sha256);
            reply.text(if whole { "ok staged\n" } else { "error: fw image incomplete\n" });
            return;
        }
        if self.received != self.size {
            reply.text("error: fw image incomplete\n");
            return;
        }
        self.receiving = false;
        let sum = self.sha256;
        if !self.matches(Slot::B, self.size, &sum).await {
            reply.text("error: fw checksum does not match\n");
            return;
        }
        let manifest = Manifest::new(self.size, sum, self.rx_version.as_str(), self.target);
        let mut block = [0xff; BLOCK];
        block[..Manifest::SIZE].copy_from_slice(&manifest.to_bytes());
        if self.slots.write(self.slots.room(), &block).await.is_err() {
            reply.text(FLASH);
            return;
        }
        self.staged = true;
        reply.text("ok staged\n");
    }

    async fn manifest(&mut self, slot: Slot) -> Option<Manifest> {
        let mut b = [0; Manifest::SIZE];
        self.slots.read(slot, self.slots.room(), &mut b).await.ok()?;
        Manifest::from_bytes(&b).filter(|m| m.size != 0 && m.size <= self.slots.room())
    }

    /// Is the SHA-256 of the first `size` bytes of the slot this one?
    async fn matches(&mut self, slot: Slot, size: u32, sha256: &[u8; 32]) -> bool {
        let mut sum = Sha256::new();
        let mut b = [0; BLOCK];
        let mut at = 0;
        while at < size {
            let n = ((size - at) as usize).min(BLOCK);
            if self.slots.read(slot, at, &mut b[..n]).await.is_err() {
                return false;
            }
            sum.update(&b[..n]);
            at += n as u32;
        }
        sum.finish() == *sha256
    }
}

const FLASH: &str = "error: fw flash\n";
const NO_MANIFEST: &str = "error: fw no manifest\n";
const UNFIT: &str = "error: fw delta does not fit\n";
const BEGIN: &str = "error: fw begin <size> <sha256> <target> <version>\n";

/// The next word of what is left of a line, at most `max` bytes of it.
fn word<'a>(rest: &mut Option<&'a str>, max: usize) -> Option<&'a str> {
    let s = (*rest)?.trim_start_matches(' ');
    if s.is_empty() {
        *rest = None;
        return None;
    }
    let end = s.find(' ').unwrap_or(s.len());
    *rest = Some(&s[end..]);
    Some(head(&s[..end], max))
}

/// The number a text starts with; 0 when it starts with none.
fn number(s: &str) -> u64 {
    s.bytes().take_while(u8::is_ascii_digit).fold(0u64, |v, c| v.saturating_mul(10).saturating_add((c - b'0') as u64))
}

/// Decodes base64, padding optional, into `out`: the number of bytes, or `None` for a text that is not base64 or
/// does not fit.
fn base64(s: &str, out: &mut [u8]) -> Option<usize> {
    let (mut acc, mut bits, mut n) = (0u32, 0, 0);
    for c in s.bytes().take_while(|&c| c != b'=') {
        let v = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        acc = acc << 6 | v as u32;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            *out.get_mut(n)? = (acc >> bits) as u8;
            n += 1;
        }
    }
    Some(n)
}

#[cfg(test)]
mod tests {
    use std::string::String;
    use std::vec::Vec;
    use std::{format, vec};

    use super::*;
    use crate::Sink;

    const ROOM: usize = 4096;
    const ERASE: usize = 1024;

    /// Two slots in memory, which behave as flash does: a write only clears bits, and erasing is by the unit
    struct Ram {
        a: Vec<u8>,
        b: Vec<u8>,
        boot: &'static str,
        state: State,
        installed: bool,
        confirmed: bool,
        fail: bool,
    }

    impl Ram {
        fn new() -> Self {
            let blank = vec![0xff; ROOM + ERASE];
            Self { a: blank.clone(), b: blank, boot: "0.1.0", state: State::Normal, installed: false, confirmed: false, fail: false }
        }
    }

    impl Slots for Ram {
        fn room(&self) -> u32 {
            ROOM as u32
        }
        fn boot(&mut self) -> Str<16> {
            let mut s = Str::new();
            let _ = s.write_str(self.boot);
            s
        }
        async fn state(&mut self) -> Result<State, Fault> {
            Ok(self.state)
        }
        async fn read(&mut self, slot: Slot, offset: u32, buf: &mut [u8]) -> Result<(), Fault> {
            let from = if slot == Slot::A { &self.a } else { &self.b };
            buf.copy_from_slice(&from[offset as usize..offset as usize + buf.len()]);
            Ok(())
        }
        async fn write(&mut self, offset: u32, block: &[u8; BLOCK]) -> Result<(), Fault> {
            let at = offset as usize;
            assert_eq!(at % BLOCK, 0);
            if self.fail {
                return Err(Fault);
            }
            if at % ERASE == 0 {
                self.b[at..at + ERASE].fill(0xff);
            }
            for (to, from) in self.b[at..at + BLOCK].iter_mut().zip(block) {
                *to &= from;
            }
            Ok(())
        }
        async fn install(&mut self) -> Result<(), Fault> {
            self.installed = true;
            Ok(())
        }
        async fn confirm(&mut self) -> Result<(), Fault> {
            self.confirmed = true;
            Ok(())
        }
    }

    struct Out(Vec<u8>);
    impl Sink for Out {
        fn out(&mut self, data: &[u8]) {
            self.0.extend_from_slice(data)
        }
    }

    fn block_on<F: core::future::Future>(f: F) -> F::Output {
        let mut f = core::pin::pin!(f);
        let mut cx = core::task::Context::from_waker(core::task::Waker::noop());
        loop {
            if let core::task::Poll::Ready(v) = f.as_mut().poll(&mut cx) {
                return v;
            }
        }
    }

    fn ask_as(u: &mut Update<Ram>, line: &str, trusted: bool) -> String {
        let mut out = Out(Vec::new());
        let mut reply = Reply { sink: &mut out, trusted };
        block_on(u.command(if line.is_empty() { None } else { Some(line) }, &mut reply));
        String::from_utf8(out.0).unwrap()
    }

    fn ask(u: &mut Update<Ram>, line: &str) -> String {
        ask_as(u, line, true)
    }

    fn hex(b: &[u8]) -> String {
        b.iter().map(|b| format!("{b:02x}")).collect()
    }

    fn b64(data: &[u8]) -> String {
        const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut s = String::new();
        for c in data.chunks(3) {
            let v = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
            for i in 0..4 {
                s.push(if i <= c.len() { T[(v >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
            }
        }
        s
    }

    fn image(n: usize) -> (Vec<u8>, String) {
        let image: Vec<u8> = (0..n as u32).map(|i| (i * 31 + 7) as u8).collect();
        let mut s = Sha256::new();
        s.update(&image);
        let sum = hex(&s.finish());
        (image, sum)
    }

    fn update() -> Update<Ram> {
        Update::new(Ram::new(), "fw-test", "1.2.3", "board")
    }

    /// Sends an image as the host does, in lines of 288 bytes
    fn send(u: &mut Update<Ram>, image: &[u8], sum: &str, version: &str) {
        assert_eq!(ask(u, &format!("begin {} {sum} board {version}", image.len())), "ok 0\n");
        let mut sent = 0;
        for piece in image.chunks(288) {
            sent += piece.len();
            assert_eq!(ask(u, &format!("data {} {}", sent - piece.len(), b64(piece))), format!("ok {sent}\n"));
        }
    }

    #[test]
    fn an_update_from_begin_to_confirm() {
        let mut u = update();
        block_on(u.start());
        assert_eq!(ask(&mut u, ""), "fw-test 1.2.3 (board), boot 0.1.0, normal, slot B: empty\n");
        let (image, sum) = image(3000);
        send(&mut u, &image, &sum, "1.3.0");
        assert_eq!(ask(&mut u, "status"), "fw-test 1.2.3 (board), boot 0.1.0, normal, receiving 3000/3000\n");
        assert_eq!(ask(&mut u, "install"), "error: fw nothing staged\n");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");
        assert_eq!(&u.slots.b[..3000], &image[..]);
        assert!(u.slots.b[3000..ROOM].iter().all(|&b| b == 0xff));
        assert_eq!(ask(&mut u, ""), "fw-test 1.2.3 (board), boot 0.1.0, normal, slot B: 1.3.0 (board)\n");
        assert_eq!(ask(&mut u, "verify"), "A no manifest, B ok 1.3.0\n");

        assert!(!u.poll(1000));
        assert_eq!(ask(&mut u, "install"), "ok restarting\n");
        assert!(u.slots.installed);
        assert_eq!(ask(&mut u, "install"), "ok restarting\n");
        assert!(!u.poll(1299));
        assert!(u.poll(1300));

        // the bootloader has exchanged the slots, and the new program starts
        let mut ram = Ram::new();
        (ram.a, ram.b, ram.state) = (u.slots.b.clone(), u.slots.a.clone(), State::Trial);
        let mut u = Update::new(ram, "fw-test", "1.3.0", "board");
        block_on(u.start());
        assert!(u.on_trial());
        assert!(!u.poll(61_000));
        assert_eq!(ask(&mut u, ""), "fw-test 1.3.0 (board), boot 0.1.0, trial 239 s left, slot B: empty\n");
        assert_eq!(ask(&mut u, &format!("begin 10 {sum} board 1.4.0")), "error: fw the running image is on trial, confirm it first\n");
        assert_eq!(ask(&mut u, "confirm"), "ok confirmed\n");
        assert!(u.slots.confirmed && !u.on_trial());
        assert!(!u.poll(TRIAL_MS + 1));
        assert_eq!(ask(&mut u, ""), "fw-test 1.3.0 (board), boot 0.1.0, confirmed, slot B: empty\n");
        assert_eq!(ask(&mut u, "verify"), "A ok 1.3.0, B no manifest\n");
        assert_eq!(ask(&mut u, "confirm"), "ok confirmed\n");
    }

    #[test]
    fn a_trial_nobody_confirms_ends_in_a_restart() {
        let mut ram = Ram::new();
        ram.state = State::Trial;
        let mut u = Update::new(ram, "fw-test", "1.3.0", "board");
        block_on(u.start());
        assert!(!u.poll(TRIAL_MS));
        assert!(u.poll(TRIAL_MS + 1));

        let mut ram = Ram::new();
        ram.state = State::Reverted;
        let mut u = Update::new(ram, "fw-test", "1.2.3", "board");
        block_on(u.start());
        assert!(!u.poll(TRIAL_MS + 1));
        assert_eq!(ask(&mut u, ""), "fw-test 1.2.3 (board), boot 0.1.0, reverted, slot B: empty\n");
    }

    #[test]
    fn what_is_refused() {
        let mut u = update();
        let (image, sum) = image(600);
        assert_eq!(ask_as(&mut u, &format!("begin 600 {sum} board 1.3.0"), false), "error: firmware can only be changed over USB or Bluetooth\n");
        assert_eq!(ask_as(&mut u, "status", false), "fw-test 1.2.3 (board), boot 0.1.0, normal, slot B: empty\n");
        assert_eq!(ask(&mut u, "fly"), "error: fw status | verify | base | begin | delta | data | end | install | confirm\n");
        assert_eq!(ask(&mut u, &format!("begin 600 {sum} board")), "error: fw begin <size> <sha256> <target> <version>\n");
        assert_eq!(ask(&mut u, "begin 600 abcd board 1.3.0"), "error: fw begin <size> <sha256> <target> <version>\n");
        assert_eq!(ask(&mut u, &format!("begin 600 {sum} other 1.3.0")), "error: fw image is for another board, this is board\n");
        assert_eq!(ask(&mut u, &format!("begin 0 {sum} board 1.3.0")), "error: fw image does not fit\n");
        assert_eq!(ask(&mut u, &format!("begin {} {sum} board 1.3.0", ROOM + 1)), "error: fw image does not fit\n");
        assert_eq!(ask(&mut u, &format!("begin 600 {}zz board 1.3.0", &sum[..62])), "error: fw bad sha256\n");
        assert_eq!(ask(&mut u, "data 0 AAAA"), "error: fw begin first\n");
        assert_eq!(ask(&mut u, "end"), "error: fw image incomplete\n");
        assert_eq!(ask(&mut u, "install"), "error: fw nothing staged\n");

        assert_eq!(ask(&mut u, &format!("begin 600 {sum} board 1.3.0")), "ok 0\n");
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&image[..288]))), "ok 288\n");
        // a piece again, a piece from the wrong place, a piece that is not base64, one past the end
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&image[..288]))), "error: fw expected 288\n");
        assert_eq!(ask(&mut u, &format!("data 300 {}", b64(&image[300..400]))), "error: fw expected 288\n");
        assert_eq!(ask(&mut u, "data 288 !!!!"), "error: fw expected 288\n");
        assert_eq!(ask(&mut u, "data 288"), "error: fw expected 288\n");
        assert_eq!(ask(&mut u, "data"), "error: fw begin first\n");
        assert_eq!(ask(&mut u, &format!("data 288 {}", b64(&[0; 313]))), "error: fw expected 288\n");
        assert_eq!(ask(&mut u, "end"), "error: fw image incomplete\n");
        assert_eq!(ask(&mut u, &format!("data 288 {}", b64(&image[288..]))), "ok 600\n");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");

        // a board without the bootloader takes nothing
        u.slots.boot = "";
        assert_eq!(ask(&mut u, ""), "fw-test 1.2.3 (board), boot none, normal, slot B: 1.3.0 (board)\n");
        assert!(ask(&mut u, &format!("begin 600 {sum} board 1.3.0")).starts_with("error: fw this board has no update bootloader"));
    }

    #[test]
    fn a_damaged_image_is_not_staged() {
        let mut u = update();
        let (mut image, sum) = image(1500);
        image[700] ^= 1;
        send(&mut u, &image, &sum, "1.3.0");
        assert_eq!(ask(&mut u, "end"), "error: fw checksum does not match\n");
        assert_eq!(ask(&mut u, "end"), "error: fw image incomplete\n");
        assert_eq!(ask(&mut u, "install"), "error: fw nothing staged\n");
        assert_eq!(ask(&mut u, ""), "fw-test 1.2.3 (board), boot 0.1.0, normal, slot B: empty\n");

        // and a second image over a first one: the first one's manifest goes when the second begins
        image[700] ^= 1;
        send(&mut u, &image, &sum, "1.3.0");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");
        let (other, sum) = super::tests::image(2000);
        assert_eq!(ask(&mut u, &format!("begin 2000 {sum} board 1.4.0")), "ok 0\n");
        assert_eq!(ask(&mut u, "install"), "error: fw nothing staged\n");
        assert_eq!(ask(&mut u, "verify"), "A no manifest, B no manifest\n");
        send(&mut u, &other, &sum, "1.4.0");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");
        assert_eq!(ask(&mut u, "verify"), "A no manifest, B ok 1.4.0\n");
        u.slots.b[5] ^= 0x40;
        assert_eq!(ask(&mut u, "verify"), "A no manifest, B DAMAGED 1.4.0\n");
    }

    #[test]
    fn flash_that_fails() {
        let mut u = update();
        let (image, sum) = image(600);
        u.slots.fail = true;
        assert_eq!(ask(&mut u, &format!("begin 600 {sum} board 1.3.0")), "error: fw flash\n");
        u.slots.fail = false;
        assert_eq!(ask(&mut u, &format!("begin 600 {sum} board 1.3.0")), "ok 0\n");
        u.slots.fail = true;
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&image[..288]))), "error: fw flash\n");
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&image[..288]))), "error: fw begin first\n");
    }

    /// A board that runs `a`, with its manifest
    fn board_with(a: &[u8]) -> Update<Ram> {
        let mut u = update();
        let mut s = Sha256::new();
        s.update(a);
        u.slots.a[..a.len()].copy_from_slice(a);
        u.slots.a[ROOM..][..Manifest::SIZE].copy_from_slice(&Manifest::new(a.len() as u32, s.finish(), "1.2.3", "board").to_bytes());
        u
    }

    #[test]
    fn a_difference_from_the_program_that_runs() {
        let (a, sum) = image(3000);
        let mut u = board_with(&a);
        assert_eq!(ask(&mut u, "base"), format!("ok 3000 {sum}\n"));
        assert_eq!(ask_as(&mut u, "base", false), "error: firmware can only be changed over USB or Bluetooth\n");

        // the same but for one byte, and three more at the end
        let mut new = a.clone();
        new[1000] ^= 1;
        new.extend_from_slice(&[7, 8, 9]);
        let mut s = Sha256::new();
        s.update(&new);
        let new_sum = hex(&s.finish());
        let stream = [0, 0xb8, 0x17, 0, 0xe8, 7, 1, new[1000], 0xcf, 15, 3, 7, 8, 9];
        let begin = format!("begin 3003 {new_sum} board 1.3.0");
        assert_eq!(ask(&mut u, "delta 14"), "error: fw begin first\n");
        assert_eq!(ask(&mut u, &begin), "ok 0\n");
        assert_eq!(ask(&mut u, "delta"), "error: fw delta <bytes>\n");
        assert_eq!(ask(&mut u, "delta 0"), "error: fw delta <bytes>\n");
        assert_eq!(ask(&mut u, "delta 4294967297"), "error: fw delta <bytes>\n");
        assert_eq!(ask(&mut u, "delta 14"), "ok 0\n");
        assert_eq!(ask(&mut u, "delta 14"), "ok 0\n"); // asked again after a lost reply
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&stream[..5]))), "ok 5\n");
        assert_eq!(ask(&mut u, "delta 14"), "error: fw begin first\n");
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&stream[..5]))), "error: fw expected 5\n");
        assert_eq!(ask(&mut u, "end"), "error: fw image incomplete\n");
        assert_eq!(ask(&mut u, &format!("data 5 {}", b64(&stream[5..]))), "ok 14\n");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");
        assert_eq!(&u.slots.b[..3003], &new[..]);

        // bytes after the program is whole, and a stream for no program of these
        assert_eq!(ask(&mut u, &begin), "ok 0\n");
        assert_eq!(ask(&mut u, "delta 15"), "ok 0\n");
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&[&stream[..], &[0]].concat()))), "error: fw delta does not fit\n");
        assert_eq!(ask(&mut u, "end"), "error: fw image incomplete\n");
        assert_eq!(ask(&mut u, "install"), "error: fw nothing staged\n");

        // flash that fails is told as that, and the next begin takes an image again
        assert_eq!(ask(&mut u, &begin), "ok 0\n");
        assert_eq!(ask(&mut u, "delta 14"), "ok 0\n");
        u.slots.fail = true;
        assert_eq!(ask(&mut u, &format!("data 0 {}", b64(&stream))), "error: fw flash\n");
        u.slots.fail = false;
        send(&mut u, &new, &new_sum, "1.3.0");
        assert_eq!(ask(&mut u, "end"), "ok staged\n");

        // a program written with a probe since is not what the manifest says: no difference can be made from it
        u.slots.a[5] ^= 1;
        assert_eq!(ask(&mut u, "base"), "error: fw slot A is not what its manifest says\n");
        let mut u = update();
        assert_eq!(ask(&mut u, "base"), "error: fw no manifest\n");
        assert_eq!(ask(&mut u, &begin), "ok 0\n");
        assert_eq!(ask(&mut u, "delta 14"), "error: fw no manifest\n");
    }

    #[test]
    fn manifest_and_file_header() {
        let m = Manifest::new(1234, [7; 32], "1.2.3", "board");
        let b = m.to_bytes();
        assert_eq!(Manifest::from_bytes(&b), Some(m));
        assert_eq!((m.version(), m.target()), ("1.2.3", "board"));
        let mut bad = b;
        bad[10] ^= 1;
        assert_eq!(Manifest::from_bytes(&bad), None);
        assert_eq!(Manifest::from_bytes(&[0xff; 84]), None);
        let h = m.file_header();
        assert_eq!(&h[..4], b"BCFW");
        assert_eq!(crc32(&h[..84]).to_le_bytes(), h[84..88]);
        assert!(h[88..].iter().all(|&b| b == 0));
        // names that are too long are cut, and a zero stays at the end of each
        let m = Manifest::new(1, [0; 32], "a-version-name-longer-than-the-room", "a-board-name-too-long");
        assert_eq!((m.version(), m.target()), ("a-version-name-longer-t", "a-board-name-to"));
    }
}
