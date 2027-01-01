// SPDX-License-Identifier: Apache-2.0
//! Microchip's Curiosity Nano boards with a SAM E51 (SAME51J20A) and a PIC32CM MC (PIC32CM1216MC00032). The SAM's core runs at
//! 120 MHz from a PLL on the chip's own 48 MHz, its parts at 48 MHz; the PIC32CM altogether at 48 MHz.
use super::{r, r16, r8, wait_us, Reg};
use crate::Pull;

#[cfg(feature = "same51_cnano")]
mod board {
    use super::*;
    pub const BOARD: &str = "same51_cnano";
    pub const HZ: u32 = 120_000_000;
    /// The LED's pin and the level that lights it; the button's, low while pressed
    pub const LED: (u8, bool) = (14, true);
    pub const BUTTON: Option<u8> = Some(15);
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PB4";
    pub const ANALOG_PINS: &str = "PA2 to PA11, PB0 to PB9";
    /// TX and RX, which are the UART's by this function of theirs: SERCOM5, pads 0 and 1
    pub const TX: u8 = 32 + 16;
    pub const RX: u8 = 32 + 17;
    pub const FUNCTION: u8 = 2;
    pub const IRQS: usize = 0x88;
    pub const UART_IRQ: u16 = 0x44;
    pub const UART: usize = 0x4300_0400;
    pub const UART_ON: (usize, u32) = (0x4000_0820, 1 << 1);
    pub const UART_CLOCK: usize = 0x23;
    pub const GENERATOR: u32 = 1; // the parts' clock
    pub const PORT: usize = 0x4100_8000;
    pub const PINS: [u32; 2] = [0x0bff_ffff, 0xc0c3_ffff];
    pub const UID: [usize; 4] = [0x0080_61fc, 0x0080_6010, 0x0080_6014, 0x0080_6018];

    pub fn clocks() {
        const DPLL: usize = 0x4000_1030;
        const RUN: u32 = 1 << 8;
        r(0x4100_6008).write(1); // the cache
        // The oscillator runs from the start: undivided for the parts, 2 MHz for the PLL to multiply by 60
        generator(1).write(6 | RUN | 1 << 16);
        generator(2).write(6 | RUN | 24 << 16);
        while GENERATORS_BUSY.read() != 0 {}
        clock(1, 2);
        r(DPLL + 4).write(59);
        while r(DPLL + 0xc).read() != 0 {}
        r(DPLL + 8).write(1 << 11); // its lock signal drops out now and then
        r8(DPLL).write(1 << 1);
        while r(DPLL + 0xc).read() != 0 {}
        while !r(DPLL + 0x10).has(1 << 1) {}
        generator(0).write(7 | RUN | 1 << 16);
        while GENERATORS_BUSY.read() != 0 {}
    }

    // ---- the ADCs
    pub const ADC: [usize; 2] = [0x4300_1c00, 0x4300_2000];
    pub const ADC_ON: (usize, u32) = (0x4000_0820, 1 << 7);
    pub const ADC_CLOCK: usize = 0x28;
    pub const REFERENCES: (u8, u32, u32) = (3, 0x1a, 1000); // the supply; a quarter of it as an input; the chip's own, in mV
    pub fn input(n: u8) -> Option<(usize, u32)> {
        Some(match n {
            2 | 3 => (0, n - 2),
            4..=11 => (0, n),
            32..=35 => (0, n - 32 + 12),
            36..=39 => (1, n - 36 + 6),
            40 | 41 => (0, n - 40 + 2),
            _ => return None,
        })
        .map(|(adc, i)| (adc, i as u32))
    }
    pub fn adc_busy(a: usize) -> bool {
        r(a + 0x30).read() != 0
    }
    pub fn adc_enable(a: usize, on: bool) {
        r16(a).modify(|v| v & !2 | (on as u16) << 1);
        while adc_busy(a) {}
    }
    pub fn adc_open(i: usize, a: usize) {
        let trim = r(0x0080_0080).read() >> if i == 1 { 16 } else { 2 }; // the factory's
        r16(a).write(1);
        while adc_busy(a) {}
        r16(a + 0x48).write((trim & 7 | (trim >> 3 & 7) << 8 | (trim >> 6 & 7) << 4) as u16);
        r16(a).write(0x200); // 6 MHz
        r16(a + 6).write(8); // a sum, not one of 16 bits
        r8(a + 0xa).write(4); // of 16
        r8(a + 0xb).write(31); // 5 us each, for sources of some kilohms
        while adc_busy(a) {}
    }
    pub const ADC_REFERENCE: usize = 8;
    pub const ADC_INPUT: usize = 4;
    pub const ADC_FLAG: usize = 0x2e;
    pub const ADC_START: usize = 0x14;
    pub const ADC_RESULT: usize = 0x40;
}

#[cfg(feature = "pic32cm_cnano")]
mod board {
    use super::*;
    pub const BOARD: &str = "pic32cm_cnano";
    pub const HZ: u32 = 48_000_000;
    /// The LED's pin and the level that lights it; the button's, low while pressed
    pub const LED: (u8, bool) = (23, false);
    pub const BUTTON: Option<u8> = Some(22);
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PA4";
    pub const ANALOG_PINS: &str = "PA2 to PA11";
    /// TX and RX, which are the UART's by this function of theirs: SERCOM1, pads 0 and 1
    pub const TX: u8 = 0;
    pub const RX: u8 = 1;
    pub const FUNCTION: u8 = 3;
    pub const IRQS: usize = 0x1b;
    pub const UART_IRQ: u16 = 10;
    pub const UART: usize = 0x4200_0800;
    pub const UART_ON: (usize, u32) = (0x4000_081c, 1 << 2);
    pub const UART_CLOCK: usize = 0x14;
    pub const GENERATOR: u32 = 0; // the parts' clock
    pub const PORT: usize = 0x4100_0000;
    pub const PINS: [u32; 2] = [0xdbcf_cfff, 0];
    pub const UID: [usize; 4] = [0x0080_a00c, 0x0080_a040, 0x0080_a044, 0x0080_a048];

    pub fn clocks() {
        r(0x4100_4004).modify(|v| v & !0x1e | 2 << 1); // two wait states for the flash
        r8(0x4000_1015).write(0); // the oscillator starts at a twelfth
        while r(0x4000_1018).read() != 0 {}
    }

    // ---- the ADCs
    pub const ADC: [usize; 2] = [0x4200_4400, 0x4200_4800];
    pub const ADC_ON: (usize, u32) = (0x4000_081c, 1 << 17);
    pub const ADC_CLOCK: usize = 0x1c;
    pub const REFERENCES: (u8, u32, u32) = (5, 0x1b, 1024); // the supply; a quarter of it as an input; the chip's own, in mV
    pub fn input(n: u8) -> Option<(usize, u32)> {
        match n {
            2 | 3 => Some((0, n as u32 - 2)),
            4..=11 => Some((0, n as u32)),
            _ => None,
        }
    }
    pub fn adc_busy(a: usize) -> bool {
        r16(a + 0x20).read() != 0
    }
    pub fn adc_enable(a: usize, on: bool) {
        r8(a).modify(|v| v & !2 | (on as u8) << 1);
        while adc_busy(a) {}
    }
    pub fn adc_open(i: usize, a: usize) {
        let trim = r(0x0080_6020).read() >> if i == 1 { 6 } else { 0 }; // the factory's
        r8(a).write(1);
        while adc_busy(a) {}
        r16(a + 0x2c).write((trim >> 3 & 7 | (trim & 7) << 8) as u16); // CALIB
        r8(a + 1).write(2); // 6 MHz
        r16(a + 0xa).write(0x10); // a sum, not one of 16 bits
        r8(a + 0xc).write(4); // of 16
        r8(a + 0xd).write(31); // 5 us each, for sources of some kilohms
        while adc_busy(a) {}
    }
    pub const ADC_REFERENCE: usize = 2;
    pub const ADC_INPUT: usize = 8;
    pub const ADC_FLAG: usize = 6;
    pub const ADC_START: usize = 0x18;
    pub const ADC_RESULT: usize = 0x24;
}
use board::{FUNCTION, GENERATOR, PINS, PORT, RX, TX, UART};
pub use board::{clocks, ANALOG_PINS, A_PIN, BOARD, BUTTON, HZ, IRQS, LED, UART_IRQ};

pub const FW: &str = "fw-sam";

const GENERATORS_BUSY: Reg = r(0x4000_1c04);
#[allow(dead_code)]
const fn generator(n: usize) -> Reg {
    r(0x4000_1c20 + 4 * n)
}
/// Gives a part its clock, by its number in the chip's manual
fn clock(part: usize, generator: u32) {
    let channel = r(0x4000_1c80 + 4 * part);
    channel.write(generator | 1 << 6);
    while !channel.has(1 << 6) {}
}

// ---- the watchdog, on the chip's own 1 kHz: four seconds

const WDT_BUSY: Reg = r(0x4000_2008);

pub fn dog_start() {
    const CTRLA: Reg<u8> = r8(0x4000_2000);
    if CTRLA.has(2) {
        return; // the chip's fuses have it on already
    }
    r8(0x4000_2001).write(9);
    CTRLA.write(2);
    while WDT_BUSY.read() != 0 {}
}
pub fn dog_feed() {
    if !WDT_BUSY.has(1 << 4) {
        r8(0x4000_200c).write(0xa5);
    }
}
pub fn restart() -> ! {
    cortex_m::peripheral::SCB::sys_reset()
}

pub fn uid(out: &mut [u8; 16]) -> usize {
    for (i, at) in board::UID.into_iter().enumerate() {
        out[4 * i..4 * i + 4].copy_from_slice(&r(at).read().to_be_bytes());
    }
    16
}

// ---- pins, by the chip's names for them: PA2, PB17

/// A register of a pin's port, a bit for each pin
fn port(n: u8, register: usize) -> Reg {
    r(PORT + 0x80 * (n as usize >> 5) + register)
}
/// The pin's own settings: 1 for a part of the chip, 2 the input on, 4 the pull
fn config(n: u8) -> Reg<u8> {
    r8(PORT + 0x80 * (n as usize >> 5) + 0x40 + (n as usize & 31))
}
/// Gives a pin to a part of the chip: A is 0
fn function(n: u8, which: u8) {
    let at = 4 * (n & 1);
    r8(PORT + 0x80 * (n as usize >> 5) + 0x30 + (n as usize & 31) / 2).modify(|v| v & !(15 << at) | which << at);
}

pub fn pin_number(name: &str) -> Option<u8> {
    let port = match *name.strip_prefix('P')?.as_bytes().first()? {
        b'A' => 0,
        b'B' => 1,
        _ => return None,
    };
    let n: u8 = name.get(2..)?.parse().ok().filter(|n| *n < 32)?;
    let there = PINS[port as usize] >> n & 1 == 1 && !(port == 0 && n >= 30); // PA30, PA31: the debug port
    let n = 32 * port + n;
    (there && ![TX, RX, LED.0].contains(&n)).then_some(n)
}
pub fn pin_mode(n: u8, out: bool, pull: Pull) {
    let bit = 1 << (n & 31);
    if out {
        port(n, 0x08).write(bit); // DIRSET
        config(n).write(2);
    } else {
        port(n, 0x04).write(bit);
        port(n, if pull == Pull::Up { 0x18 } else { 0x14 }).write(bit); // the level of an input is its pull's way
        config(n).write(if pull == Pull::None { 2 } else { 2 | 4 });
    }
}
pub fn pin_is_output(n: u8) -> bool {
    port(n, 0).has(1 << (n & 31))
}
pub fn pin_write(n: u8, high: bool) {
    port(n, if high { 0x18 } else { 0x14 }).write(1 << (n & 31));
}
pub fn pin_read(n: u8) -> bool {
    port(n, 0x20).has(1 << (n & 31))
}

// ---- the UART, the debugger's serial port

const FLAGS: Reg<u8> = r8(UART + 0x18);
const STATUS: Reg<u16> = r16(UART + 0x1a);
const DATA: Reg<u16> = r16(UART + 0x28);

pub fn uart_start() {
    const CTRLA: Reg = r(UART);
    const BUSY: Reg = r(UART + 0x1c);
    r(board::UART_ON.0).set(board::UART_ON.1);
    clock(board::UART_CLOCK, GENERATOR);
    CTRLA.write(1); // from its reset
    while BUSY.has(1) {}
    r16(UART + 0xc).write(26); // 48 MHz / (16 x 26 and no eighths): 115385 baud
    r(UART + 4).write(3 << 16); // both ways
    while BUSY.read() != 0 {}
    r8(UART + 0x16).write(4); // told of what comes
    CTRLA.write(0x4010_2006); // its own clock, the lowest bit first, 16 samples, TX on pad 0 and RX on pad 1, on
    while BUSY.read() != 0 {}
    for n in [TX, RX] {
        function(n, FUNCTION);
        config(n).write(1 | 2);
    }
}
pub fn uart_ready() -> bool {
    FLAGS.has(1)
}
pub fn uart_send(c: u8) {
    DATA.write(c as u16);
}
pub fn uart_sent() -> bool {
    FLAGS.has(1) // the last byte has a moment more, which the restart waits anyway
}
pub fn uart_interrupt(took: impl Fn(u8)) {
    while FLAGS.has(4) {
        let status = STATUS.read(); // of the byte about to be read
        let c = DATA.read() as u8;
        STATUS.write(status);
        if status & 2 == 0 {
            took(c); // else not a byte: the debugger moves the line when its port is opened
        }
    }
}

// ---- the ADCs: against the supply, which is measured each time: a quarter of it against the chip's own reference

/// The sum of 16 readings, 12 bits each
fn sample(a: usize, reference: u8, input: u32) -> u32 {
    board::adc_enable(a, false);
    r8(a + board::ADC_REFERENCE).write(reference);
    r16(a + board::ADC_INPUT).write(0x1800 | input as u16); // against ground
    while board::adc_busy(a) {}
    board::adc_enable(a, true);
    let mut v = 0;
    for _ in 0..2 {
        // the first after a change of reference does not count
        r8(a + board::ADC_FLAG).write(1);
        r8(a + board::ADC_START).write(2);
        while !r8(a + board::ADC_FLAG).has(1) {}
        v = r16(a + board::ADC_RESULT).read() as u32;
    }
    v
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name)?;
    let (which, input) = board::input(n)?;
    for i in 0..=which {
        // the first in any case: it measures the supply
        if !r(board::ADC_ON.0).has(board::ADC_ON.1 << i) {
            r(board::ADC_ON.0).set(board::ADC_ON.1 << i);
            clock(board::ADC_CLOCK + i, GENERATOR);
            board::adc_open(i, board::ADC[i]);
            r(0x4000_181c).set(1 << 2); // the chip's reference, for the ADC to see
            wait_us(100);
        }
    }
    let (supply, quarter, own) = board::REFERENCES;
    let quarter = sample(board::ADC[0], 0, quarter) * own / 16 / 4095;
    let was = config(n).read();
    function(n, 1);
    config(n).write(1); // the pin's pull does nothing meanwhile
    let mv = sample(board::ADC[which], supply, input) * quarter / 16 * 4 / 4095;
    config(n).write(was);
    Some(mv)
}

/// 0: craft does not know these chips' thermometers yet.
pub fn temperature() -> i32 {
    0
}
