// SPDX-License-Identifier: Apache-2.0
//! The whole way round on a flash in memory: an image received over `++fw`, the bootloader's exchange, the trial,
//! and both ends of it.

use core::cell::{Cell, RefCell};

use craftcore::fw::{Update, TRIAL_MS};
use craftcore::{Craft, Device, Info, Input, Platform, Reply, Sha256, Sink};
use craftcore_boot::layout::STM32WL_256K as LAYOUT;
use craftcore_boot::{prepare, BootSlots};
use embedded_storage::nor_flash::{ErrorType, NorFlash, NorFlashErrorKind, ReadNorFlash};

const PAGE: usize = 2048;

/// 256 kB that behave as flash does: writing only clears bits, in words of eight bytes, and erasing is by the page.
/// The second is a word that reads as erased and is refused until its page is erased, as a reset can leave one
struct Ram(Vec<u8>, Option<u32>);

impl ErrorType for Ram {
    type Error = NorFlashErrorKind;
}

impl ReadNorFlash for Ram {
    const READ_SIZE: usize = 1;
    fn read(&mut self, offset: u32, bytes: &mut [u8]) -> Result<(), NorFlashErrorKind> {
        bytes.copy_from_slice(&self.0[offset as usize..offset as usize + bytes.len()]);
        Ok(())
    }
    fn capacity(&self) -> usize {
        self.0.len()
    }
}

impl NorFlash for Ram {
    const WRITE_SIZE: usize = 8;
    const ERASE_SIZE: usize = PAGE;
    fn erase(&mut self, from: u32, to: u32) -> Result<(), NorFlashErrorKind> {
        self.1 = self.1.filter(|at| !(from..to).contains(at));
        assert!(from as usize % PAGE == 0 && to as usize % PAGE == 0);
        self.0[from as usize..to as usize].fill(0xff);
        Ok(())
    }
    fn write(&mut self, offset: u32, bytes: &[u8]) -> Result<(), NorFlashErrorKind> {
        if self.1.is_some_and(|at| (offset..offset + bytes.len() as u32).contains(&at)) {
            return Err(NorFlashErrorKind::Other);
        }
        assert!(offset % 8 == 0 && bytes.len() % 8 == 0);
        for (to, from) in self.0[offset as usize..].iter_mut().zip(bytes) {
            assert!(*to == 0xff || *to == *from || *from == 0, "flash written twice at {offset:#x}");
            *to &= from;
        }
        Ok(())
    }
}

struct Board<'a> {
    update: Update<BootSlots<'a, Ram>>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..4].copy_from_slice(&[1, 2, 3, 4]);
        4
    }
    fn reboot(&mut self) {}
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.update.command(args, reply).await
    }
}

struct Nothing;
impl Device for Nothing {}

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

/// A firmware of the given version, started on the flash: what its bootloader does first, then craftcore
struct Running<'a> {
    craft: Craft<Board<'a>, Nothing>,
    input: Input<512>,
}

impl<'a> Running<'a> {
    fn start(flash: &'a RefCell<Ram>, feed: &'a dyn Fn(), version: &'static str) -> Self {
        prepare::<_, PAGE>(flash, &LAYOUT, feed).unwrap();
        let mut update = Update::new(BootSlots::new(flash, LAYOUT, feed), "fw-test", version, "board");
        block_on(update.start());
        let info = Info { name: "test", title: "Test", what: "Test device", fw: "fw-test", version };
        Self { craft: Craft::new(info, Board { update }, Nothing), input: Input::new(true) }
    }

    fn ask(&mut self, line: &str) -> String {
        let mut out = Out(Vec::new());
        for &c in line.as_bytes().iter().chain(b"\n") {
            block_on(self.craft.feed(&mut self.input, c, &mut out));
        }
        String::from_utf8(out.0).unwrap()
    }

    /// Sends an image as the host's update tool does
    fn send(&mut self, image: &[u8], version: &str) {
        let mut sum = Sha256::new();
        sum.update(image);
        let sum: String = sum.finish().iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(self.ask(&format!("++fw begin {} {sum} board {version}", image.len())), "ok 0\n");
        let mut sent = 0;
        for piece in image.chunks(288) {
            assert_eq!(self.ask(&format!("++fw data {sent} {}", b64(piece))), format!("ok {}\n", sent + piece.len()));
            sent += piece.len();
        }
        assert_eq!(self.ask("++fw end"), "ok staged\n");
    }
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

fn image(n: usize, seed: u32) -> Vec<u8> {
    (0..n as u32).map(|i| (i.wrapping_mul(2654435761).wrapping_add(seed) >> 13) as u8).collect()
}

fn slot_a(flash: &RefCell<Ram>, n: usize) -> Vec<u8> {
    flash.borrow().0[LAYOUT.active.at as usize..][..n].to_vec()
}

/// A flash with a bootloader's version and a first program in slot A, as a debug probe leaves it
fn fresh(first: &[u8]) -> RefCell<Ram> {
    let mut ram = Ram(vec![0xff; 256 * 1024], None);
    ram.0[LAYOUT.settings.at as usize..][..LAYOUT.settings.size as usize].fill(0x5e);
    ram.0[LAYOUT.boot_version() as usize..][..16].copy_from_slice(b"0.1.0\0\0\0\0\0\0\0\0\0\0\0");
    ram.0[LAYOUT.active.at as usize..][..first.len()].copy_from_slice(first);
    RefCell::new(ram)
}

#[test]
fn the_layout_fits_the_chip() {
    let l = LAYOUT;
    for area in [l.state, l.settings, l.active, l.staging] {
        assert!(area.at as usize % PAGE == 0 && area.size as usize % PAGE == 0);
    }
    assert_eq!(l.state.at + l.state.size, l.settings.at);
    assert_eq!(l.settings.at + l.settings.size, l.active.at);
    assert_eq!(l.active.at + l.active.size, l.staging.at);
    assert_eq!(l.staging.at + l.staging.size, 256 * 1024);
    assert_eq!(l.staging.size, l.active.size + PAGE as u32);
}

#[test]
fn update_trial_and_confirm() {
    let (old, new) = (image(40_000, 1), image(70_001, 2));
    let flash = fresh(&old);
    let fed = Cell::new(0u32);
    let feed = || fed.set(fed.get() + 1);

    let mut fw = Running::start(&flash, &feed, "1.0.0");
    assert_eq!(fw.ask("++fw"), "fw-test 1.0.0 (board), boot 0.1.0, normal, slot B: empty\n");
    assert_eq!(fw.ask("++fw verify"), "A no manifest, B no manifest\n");
    fw.send(&new, "1.1.0");
    assert_eq!(fw.ask("++fw"), "fw-test 1.0.0 (board), boot 0.1.0, normal, slot B: 1.1.0 (board)\n");
    assert_eq!(slot_a(&flash, old.len()), old);
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");
    let before = fed.get();

    // restart: the bootloader exchanges the slots, and the new program is on trial
    let mut fw = Running::start(&flash, &feed, "1.1.0");
    assert!(fed.get() - before > 200, "the watchdog is fed through the exchange");
    assert_eq!(slot_a(&flash, new.len()), new);
    assert_eq!(fw.ask("++fw"), "fw-test 1.1.0 (board), boot 0.1.0, trial 300 s left, slot B: empty\n");
    assert_eq!(fw.ask("++fw verify"), "A ok 1.1.0, B no manifest\n");
    assert!(fw.craft.platform.update.on_trial());
    assert_eq!(fw.ask("++fw confirm"), "ok confirmed\n");

    // and stays over the next restarts
    for _ in 0..2 {
        let mut fw = Running::start(&flash, &feed, "1.1.0");
        assert_eq!(slot_a(&flash, new.len()), new);
        assert_eq!(fw.ask("++fw"), "fw-test 1.1.0 (board), boot 0.1.0, normal, slot B: empty\n");
        assert!(!fw.craft.platform.update.poll(TRIAL_MS + 1));
    }

    // A second update over the first. The exchange leaves the previous program in slot B one page further on than
    // an image is received to, for the way back: craftcore sees no image there
    let third = image(111_000, 3);
    let mut fw = Running::start(&flash, &feed, "1.1.0");
    fw.send(&third, "1.2.0");
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");
    let mut fw = Running::start(&flash, &feed, "1.2.0");
    assert_eq!(slot_a(&flash, third.len()), third);
    assert_eq!(fw.ask("++fw"), "fw-test 1.2.0 (board), boot 0.1.0, trial 300 s left, slot B: empty\n");
    assert_eq!(fw.ask("++fw verify"), "A ok 1.2.0, B no manifest\n");
    // and nothing of it all touched the settings
    assert!(flash.borrow().0[LAYOUT.settings.at as usize..][..LAYOUT.settings.size as usize].iter().all(|&b| b == 0x5e));
    assert_eq!(flash.borrow().0[LAYOUT.staging.at as usize + PAGE..][..new.len()], new[..]);
}

#[test]
fn an_update_as_its_difference_from_the_program_the_exchange_left() {
    let (old, new) = (image(40_000, 1), image(70_001, 2));
    let flash = fresh(&old);
    let feed = || ();
    let mut fw = Running::start(&flash, &feed, "1.0.0");
    assert_eq!(fw.ask("++fw base"), "error: fw no manifest\n"); // as a debug probe leaves it
    fw.send(&new, "1.1.0");
    fw.ask("++fw install");
    let mut fw = Running::start(&flash, &feed, "1.1.0");
    assert!(fw.ask("++fw base").starts_with("ok 70001 "));
    fw.ask("++fw confirm");

    // the same program with one byte changed: 1000 as they are, one not, the rest as they are
    let mut third = new.clone();
    third[1000] ^= 1;
    let stream = [0, 0xf1, 0xa2, 4, 0, 0xe8, 7, 1, third[1000], 0x88, 0x9b, 4];
    let mut sum = Sha256::new();
    sum.update(&third);
    let sum: String = sum.finish().iter().map(|b| format!("{b:02x}")).collect();
    assert_eq!(fw.ask(&format!("++fw begin 70001 {sum} board 1.2.0")), "ok 0\n");
    assert_eq!(fw.ask(&format!("++fw delta {}", stream.len())), "ok 0\n");
    let (mut at, mut lines) = (0, 0);
    while at < stream.len() {
        at = fw.ask(&format!("++fw data {at} {}", b64(&stream[at..]))).trim().strip_prefix("ok ").unwrap().parse().unwrap();
        lines += 1;
    }
    assert_eq!(lines, 9); // 8 kB at a time
    assert_eq!(fw.ask("++fw end"), "ok staged\n");
    assert_eq!(slot_a(&flash, new.len()), new);
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");
    let mut fw = Running::start(&flash, &feed, "1.2.0");
    assert_eq!(slot_a(&flash, third.len()), third);
    assert!(fw.ask("++fw verify").starts_with("A ok 1.2.0"));
}

#[test]
fn a_word_of_the_notes_that_the_flash_refuses() {
    let new = image(30_000, 2);
    let flash = fresh(&image(40_000, 1));
    let feed = || ();
    let refused = Some(LAYOUT.state.at + 8);
    let mut fw = Running::start(&flash, &feed, "1.0.0");
    flash.borrow_mut().1 = refused;
    fw.send(&new, "1.1.0");
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");
    let mut fw = Running::start(&flash, &feed, "1.1.0");
    assert_eq!(slot_a(&flash, new.len()), new);
    flash.borrow_mut().0[LAYOUT.state.at as usize + 8..][..8].fill(0xff);
    flash.borrow_mut().1 = refused;
    assert_eq!(fw.ask("++fw confirm"), "ok confirmed\n");
    let mut fw = Running::start(&flash, &feed, "1.1.0");
    assert_eq!(slot_a(&flash, new.len()), new);
    assert!(fw.ask("++fw").contains("normal"));
}

#[test]
fn a_program_nobody_confirms_goes_back() {
    let (old, new) = (image(40_000, 1), image(52_345, 2));
    let flash = fresh(&old);
    let feed = || ();

    let mut fw = Running::start(&flash, &feed, "1.0.0");
    fw.send(&new, "1.1.0");
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");

    let mut fw = Running::start(&flash, &feed, "1.1.0");
    assert_eq!(slot_a(&flash, new.len()), new);
    assert!(!fw.craft.platform.update.poll(TRIAL_MS));
    assert!(fw.craft.platform.update.poll(TRIAL_MS + 1), "five minutes without a confirmation: restart");

    // the restart: the bootloader changes the slots back
    let mut fw = Running::start(&flash, &feed, "1.0.0");
    assert_eq!(slot_a(&flash, old.len()), old);
    assert_eq!(fw.ask("++fw"), "fw-test 1.0.0 (board), boot 0.1.0, reverted, slot B: 1.1.0 (board)\n");
    assert_eq!(fw.ask("++fw verify"), "A no manifest, B ok 1.1.0\n");
    assert!(!fw.craft.platform.update.poll(TRIAL_MS + 1));

    // and the program that came back takes the next image
    let third = image(9_000, 3);
    fw.send(&third, "1.2.0");
    assert_eq!(fw.ask("++fw install"), "ok restarting\n");
    let mut fw = Running::start(&flash, &feed, "1.2.0");
    assert_eq!(slot_a(&flash, third.len()), third);
    assert_eq!(fw.ask("++fw confirm"), "ok confirmed\n");
}

#[test]
fn an_image_larger_than_the_room() {
    let flash = fresh(&image(1000, 1));
    let feed = || ();
    let mut fw = Running::start(&flash, &feed, "1.0.0");
    let room = LAYOUT.active.size as usize - PAGE;
    let sum = "0".repeat(64);
    assert_eq!(fw.ask(&format!("++fw begin {} {sum} board 1.1.0", room + 1)), "error: fw image does not fit\n");
    assert_eq!(fw.ask(&format!("++fw begin {room} {sum} board 1.1.0")), "ok 0\n");
}

#[test]
fn a_board_without_the_bootloader() {
    let flash = RefCell::new(Ram(vec![0xff; 256 * 1024], None));
    let feed = || ();
    let mut fw = Running::start(&flash, &feed, "1.0.0");
    assert_eq!(fw.ask("++fw"), "fw-test 1.0.0 (board), boot none, normal, slot B: empty\n");
    assert!(fw.ask(&format!("++fw begin 100 {} board 1.1.0", "0".repeat(64))).starts_with("error: fw this board has no"));
}
