// SPDX-License-Identifier: Apache-2.0
//! The line protocol on a desk: bytes from standard input, replies to standard output. The same test device as
//! tests/line_host.c, which does this with the C craftcore: tests/run.sh feeds both the same bytes and compares.
use std::fmt::Write as _;
use std::io::{Read, Write};

use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink};

struct Desk {
    led: bool,
}

impl Platform for Desk {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..8].copy_from_slice(&[0xE6, 0x61, 0x38, 0x52, 0x83, 0x4B, 0x2D, 0x0F]);
        8
    }
    fn reboot(&mut self) {
        std::io::stdout().write_all(b"[restart]\n").unwrap();
    }
    fn led(&mut self, on: bool) {
        self.led = on;
    }
    fn led_state(&self) -> bool {
        self.led
    }
    fn command(&mut self, line: &str, reply: &mut Reply) -> bool {
        let Some(a) = is_cmd(line, "plat") else { return false };
        let _ = writeln!(reply, "plat {} {}", a.unwrap_or("-"), reply.trusted() as i32);
        true
    }
    fn help(&self) -> &str {
        "++plat [x]  "
    }
    fn fw(&mut self, args: Option<&str>, reply: &mut Reply) {
        let _ = writeln!(reply, "fw {} {}", args.unwrap_or("-"), reply.trusted() as i32);
    }
}

struct Test;

impl Device for Test {
    fn command(&mut self, line: &str, reply: &mut Reply) -> bool {
        if let Some(a) = is_cmd(line, "echo") {
            let _ = writeln!(reply, "[{}]", a.unwrap_or(""));
        } else if let Some(a) = is_cmd(line, "num") {
            reply.int(craftcore::atoi(a.unwrap_or("")));
        } else {
            return false;
        }
        true
    }
    fn line(&mut self, data: &[u8], reply: &mut Reply) {
        let _ = write!(reply, "line {}: ", data.len());
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++echo TEXT  ++num N\n"
    }
}

struct Stdout;

impl Sink for Stdout {
    fn out(&mut self, data: &[u8]) {
        std::io::stdout().write_all(data).unwrap();
    }
}

fn main() {
    let info = Info { name: "desk", title: "Desk", what: "Desk test device", fw: "fw-test", version: "1.2.3" };
    let mut craft = Craft::new(info, Desk { led: false }, Test);
    let mut input = Input::<512>::new(true);
    let mut bytes = Vec::new();
    std::io::stdin().read_to_end(&mut bytes).unwrap();
    for c in bytes {
        craft.feed(&mut input, c, &mut Stdout);
    }
}
