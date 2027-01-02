// SPDX-License-Identifier: Apache-2.0
//! `++fw` on a flash in memory, for tests/delta.mjs, as tests/fw_pico.c does it with the C craftcore: `fw_host OLD.fw
//! B.bin` has OLD.fw's program in slot A, reads lines from standard input and answers them as a board does; "slot B"
//! writes what slot B holds to B.bin.
use std::fmt::Write as _;
use std::io::{BufRead, Write};

use craftcore::fw::{Fault, Manifest, Slot, Slots, State, Update, BLOCK};
use craftcore::{Craft, Device, Info, Input, Platform, Reply, Sink, Str};

const ROOM: usize = 0xf_f000;
const UNIT: usize = 4096;

struct Ram {
    a: Vec<u8>,
    b: Vec<u8>,
    erased: u32,
}

impl Slots for Ram {
    fn room(&self) -> u32 {
        ROOM as u32
    }
    fn boot(&mut self) -> Str<16> {
        let mut s = Str::new();
        let _ = s.write_str("1");
        s
    }
    async fn state(&mut self) -> Result<State, Fault> {
        Ok(State::Normal)
    }
    async fn read(&mut self, slot: Slot, offset: u32, buf: &mut [u8]) -> Result<(), Fault> {
        let from = if slot == Slot::A { &self.a } else { &self.b };
        buf.copy_from_slice(&from[offset as usize..][..buf.len()]);
        Ok(())
    }
    async fn write(&mut self, offset: u32, block: &[u8; BLOCK]) -> Result<(), Fault> {
        let at = offset as usize;
        assert_eq!(at % BLOCK, 0);
        if at % UNIT == 0 {
            self.b[at..at + UNIT].fill(0xff);
            self.erased += 1;
        }
        for (to, from) in self.b[at..].iter_mut().zip(block) {
            *to &= from;
        }
        Ok(())
    }
    async fn install(&mut self) -> Result<(), Fault> {
        Ok(())
    }
    async fn confirm(&mut self) -> Result<(), Fault> {
        Ok(())
    }
}

struct Desk(Update<Ram>);
impl Platform for Desk {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[0] = 1;
        1
    }
    fn reboot(&mut self) {}
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.0.command(args, reply).await
    }
}

struct Nothing;
impl Device for Nothing {}

struct Out;
impl Sink for Out {
    fn out(&mut self, data: &[u8]) {
        std::io::stdout().write_all(data).unwrap();
    }
}

fn now<F: std::future::Future>(f: F) -> F::Output {
    let mut cx = std::task::Context::from_waker(std::task::Waker::noop());
    match std::pin::pin!(f).poll(&mut cx) {
        std::task::Poll::Ready(v) => v,
        std::task::Poll::Pending => panic!("nothing here waits"),
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let old = std::fs::read(&args[1]).unwrap();
    let (head, image) = old.split_at(96);
    let text = |b: &[u8]| String::from_utf8(b.iter().copied().take_while(|&c| c != 0).collect()).unwrap();
    let manifest = Manifest::new(image.len() as u32, head[12..44].try_into().unwrap(), &text(&head[44..68]), &text(&head[68..84]));
    let mut ram = Ram { a: vec![0xff; ROOM + UNIT], b: vec![0xff; ROOM + UNIT], erased: 0 };
    ram.a[..image.len()].copy_from_slice(image);
    ram.a[ROOM..][..Manifest::SIZE].copy_from_slice(&manifest.to_bytes());

    let info = Info { name: "fw", title: "Fw", what: "Fw", fw: "fw-test", version: "1.0.0" };
    let mut craft = Craft::new(info, Desk(Update::new(ram, info.fw, info.version, "test")), Nothing);
    let mut input = Input::<512>::new(true);
    for line in std::io::stdin().lock().lines() {
        let line = line.unwrap();
        if line == "slot B" {
            std::fs::write(&args[2], &craft.platform.0.slots.b).unwrap();
            println!("ok");
        } else {
            for &c in line.as_bytes().iter().chain(b"\n") {
                now(craft.feed(&mut input, c, &mut Out));
            }
        }
        let erased = std::mem::take(&mut craft.platform.0.slots.erased);
        assert!(erased <= 4, "{erased} units erased for one line: it keeps the sender waiting");
        std::io::stdout().flush().unwrap();
    }
}
