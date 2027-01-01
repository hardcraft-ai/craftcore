// SPDX-License-Identifier: Apache-2.0
//! Analog Devices' MAX32657 evaluation kit. The core runs at 50 MHz from the chip's own oscillator, the parts at half of it. The chip
//! starts in the secure state and the program stays in it: the addresses are the secure ones.
use super::{r, Reg};
use crate::Pull;

pub const BOARD: &str = "max32657";
pub const FW: &str = "fw-max32";
pub const HZ: u32 = 50_000_000;
/// The green LED and the level that lights it; the button SW2, low while pressed
pub const LED: (u8, bool) = (13, true);
pub const BUTTON: Option<u8> = Some(12);
/// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
pub const A_PIN: &str = "P0.3";
pub const ANALOG_PINS: &str = "none, the chip has no converter";
/// Not for programs: the LED and the UART
const TAKEN: &[u8] = &[13, TX, RX];
const TX: u8 = 9;
const RX: u8 = 5;
pub const IRQS: usize = 0x46 - 16;
pub const UART_IRQ: u16 = 11;

const CLKCTRL: Reg = r(0x5000_0008);
const PCLKDIS0: Reg = r(0x5000_0024);
const PCLKDIS1: Reg = r(0x5000_0048);

pub fn clocks() {
    CLKCTRL.set(1 << 18); // the 50 MHz oscillator
    while !CLKCTRL.has(1 << 26) {}
    CLKCTRL.clear(0xe00 | 0x1c0); // it, undivided
    while !CLKCTRL.has(1 << 13) {}
    r(0x5002_a100).set(1); // the cache before the flash
    PCLKDIS0.clear(1 | 1 << 9); // the pins and the UART
    PCLKDIS1.clear(1 << 27); // the watchdog
}

// ---- the watchdog: each of its commands is two writes that belong together

const WDT_CTRL: Reg = r(0x5000_3000);

fn dog(a: u32, b: u32) {
    critical_section::with(|_| {
        r(0x5000_3004).write(a);
        r(0x5000_3004).write(b);
    });
}
pub fn dog_start() {
    dog(0xde, 0xad); // off
    WDT_CTRL.clear(1 << 8);
    r(0x5000_3008).write(0); // the parts' clock
    WDT_CTRL.write(0x845); // restarts the chip 2^27 clocks (5.4 s) after the last feeding
    dog_feed();
    dog(0xfe, 0xed); // on
    WDT_CTRL.set(1 << 8);
}
pub fn dog_feed() {
    dog(0xa5, 0x5a);
}
pub fn restart() -> ! {
    cortex_m::peripheral::SCB::sys_reset()
}

/// The serial number, from the flash's information block: two pairs of words hold 48 bits each, the last eight of them its
/// checksum, which is left out. The block is opened for reading and closed again.
pub fn uid(out: &mut [u8; 16]) -> usize {
    const ACTRL: Reg = r(0x5002_9040);
    critical_section::with(|_| {
        for key in [0x1234, 0x55bc_be69, 0x7688_c189, 0x8230_6612] {
            ACTRL.write(key);
        }
        for i in 0..2 {
            let word = |n: usize| r(0x1200_0000 + 4 * n).read();
            let v = (word(2 * i) >> 15) as u64 | ((word(2 * i + 1) & 0x7fff_ffff) as u64) << 17;
            out[6 * i..6 * i + 6].copy_from_slice(&v.to_le_bytes()[..6]);
        }
        ACTRL.write(0xdead_beef);
    });
    out[11] = 0;
    11
}

// ---- pins, by the chip's names for them: P0.0 to P0.13

/// A register of the port, a bit for each pin
const fn port(register: usize) -> Reg {
    r(0x5000_8000 + register)
}
const EN0_SET: Reg = port(0x04);
const OUTEN: Reg = port(0x0c);
const INEN: Reg = port(0x30);
const PADCTRL: Reg = port(0x60);
const PSSEL: Reg = port(0xb8);

pub fn pin_number(name: &str) -> Option<u8> {
    let n: u8 = name.strip_prefix("P0.")?.parse().ok()?;
    (n <= 13 && !TAKEN.contains(&n)).then_some(n)
}
pub fn pin_mode(n: u8, out: bool, pull: Pull) {
    let bit = 1 << n;
    if out {
        port(0x10).write(bit); // OUTEN_SET
    } else {
        port(0x14).write(bit);
        if pull == Pull::None { PADCTRL.clear(bit) } else { PADCTRL.set(bit) }
        if pull == Pull::Up { PSSEL.set(bit) } else { PSSEL.clear(bit) }
    }
    INEN.set(bit); // the input on in every mode, to read the pin itself
    EN0_SET.write(bit);
}
pub fn pin_is_output(n: u8) -> bool {
    OUTEN.has(1 << n)
}
pub fn pin_write(n: u8, high: bool) {
    port(if high { 0x1c } else { 0x20 }).write(1 << n);
}
pub fn pin_read(n: u8) -> bool {
    port(0x24).has(1 << n)
}

// ---- the UART on P0.9 (TX) and P0.5 (RX), the J-Link's serial port

const CTRL: Reg = r(0x5004_2000);
const STATUS: Reg = r(0x5004_2004);
const INTFL: Reg = r(0x5004_200c);
const FIFO: Reg = r(0x5004_2020);
const BROKEN: u32 = 1; // INTFL: a byte without its stop bit

pub fn uart_start() {
    const RST0: Reg = r(0x5000_0004);
    let pins = 1 << TX | 1 << RX;
    RST0.write(1 << 11);
    while RST0.has(1 << 11) {}
    r(0x5004_2014).write(5); // OSR
    r(0x5004_2010).write((HZ / 2 + 115_200 / 2) / 115_200); // CLKDIV
    CTRL.write(0x8c01); // 8 bits, its clock on, told of every byte
    while !CTRL.has(1 << 19) {}
    // The pins to their first function, the UART's, with a pull-up for a line nobody drives
    PADCTRL.set(pins);
    PSSEL.set(pins);
    INEN.set(1 << RX);
    port(0x7c).write(pins); // EN2_CLR, EN1_CLR, EN0_CLR
    port(0x70).write(pins);
    port(0x08).write(pins);
    r(0x5004_2008).write(1 << 4); // INTEN
}
pub fn uart_ready() -> bool {
    !STATUS.has(1 << 7)
}
pub fn uart_send(c: u8) {
    FIFO.write(c as u32);
}
pub fn uart_sent() -> bool {
    !STATUS.has(1)
}
/// The J-Link holds the line low for a moment when its port is first opened. The UART takes that for a zero byte, says only
/// after it that its stop bit was missing, and then gives one or two of all ones as the line rises: none is taken.
pub fn uart_interrupt(took: impl Fn(u8)) {
    use core::sync::atomic::{AtomicU32, Ordering::Relaxed};
    static BROKEN_AT: AtomicU32 = AtomicU32::new(0); // milliseconds; 0: not lately
    INTFL.write(INTFL.read());
    while !STATUS.has(1 << 4) {
        let c = FIFO.read() as u8;
        if c == 0 {
            // two bits' time for the flag: no text has a zero
            let from = embassy_time_driver::now();
            while !INTFL.has(BROKEN) && embassy_time_driver::now() - from < 18 {}
            if INTFL.has(BROKEN) {
                INTFL.write(BROKEN);
                BROKEN_AT.store(crate::ms().max(1), Relaxed);
                continue;
            }
        }
        let at = BROKEN_AT.load(Relaxed);
        if at != 0 && crate::ms().wrapping_sub(at) >= 100 {
            BROKEN_AT.store(0, Relaxed);
        } else if at != 0 && c == 0xff {
            continue;
        }
        took(c);
    }
}

/// 0: the chip has no thermometer that a program can read.
pub fn temperature() -> i32 {
    0
}
/// None for every pin: the chip has no converter.
pub fn millivolts(_name: &str) -> Option<u32> {
    None
}
