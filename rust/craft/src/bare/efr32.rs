// SPDX-License-Identifier: Apache-2.0
//! Silicon Labs' EFR32MG22, EFR32MG24 and SiMG301 on their kits. The chip runs from its own oscillators as a restart leaves
//! them: on an EFR32 the core at 20 MHz and the parts at 19 MHz, on a SiMG301 both at 38 MHz.
use super::{r, Reg};
use crate::Pull;

const PB: u8 = 16;
const PD: u8 = 48;

#[cfg(feature = "efr32mg22")]
mod board {
    use super::*;
    pub const BOARD: &str = "efr32mg22";
    /// The LED's pin and the level that lights it; the button's, low while pressed
    pub const LED: (u8, bool) = (4, true);
    pub const BUTTON: Option<u8> = None;
    /// The UART's pins, and one that is held high from the start for the board's own sake
    pub const TX: u8 = 5;
    pub const RX: u8 = 6;
    pub const HIGH: Option<u8> = None;
    pub const PINS: [u16; 4] = [0x1ff, 0x1f, 0xff, 0xf];
    pub const IRQS: usize = 0x40;
    pub const UART_IRQ: u16 = 0x3e;
    // The parts: the clocks, the watchdog, the pins, the UART (EUART0) and the ADC, where they start
    pub const CMU: usize = 0x5000_8000;
    pub const WDOG: usize = 0x5a01_8000;
    pub const GPIO: usize = 0x5003_c004;
    pub const UART: usize = 0x5a03_0000;
    pub const ADC: usize = 0x5a00_4000;
    pub const ID: usize = 0x0fe0_8048;
    pub const TEMP: usize = 0x5000_4088;
    /// CLKEN0, and in it: the pins, the UART, the watchdog, its oscillator
    pub const CLOCKS: [(usize, u32); 1] = [(0x64, 0x580_2000)];
    pub const UART_CLOCKS: &[(usize, u32)] = &[(0x220, 1)];
    /// TXROUTE, RXROUTE, ROUTEEN from GPIO's start, and the TX bit of the last
    pub const ROUTE: (usize, usize, usize, u32) = (0x4d0, 0x4cc, 0x4c0, 2);
    /// FRAMECFG, CLKDIV, CMD, RXDATA, TXDATA, STATUS, IF, IEN, SYNCBUSY
    pub const U: [usize; 9] = [0x10, 0x28, 0x30, 0x34, 0x3c, 0x40, 0x44, 0x48, 0x4c];
}

#[cfg(feature = "efr32mg24")]
mod board {
    use super::*;
    pub const BOARD: &str = "efr32mg24";
    /// The LED's pin and the level that lights it; the button BTN0, low while pressed
    pub const LED: (u8, bool) = (PB + 2, true);
    pub const BUTTON: Option<u8> = Some(PB + 1);
    /// The UART's pins, and one that is held high from the start: PB0 joins the UART to the xG24 Pro Kit's J-Link
    pub const TX: u8 = 8;
    pub const RX: u8 = 9;
    pub const HIGH: Option<u8> = Some(PB);
    pub const PINS: [u16; 4] = [0x3ff, 0x3f, 0x3ff, 0x3f];
    pub const IRQS: usize = 0x4c;
    pub const UART_IRQ: u16 = 11;
    // The parts: the clocks, the watchdog, the pins, the UART (EUSART0) and the ADC, where they start
    pub const CMU: usize = 0x5000_8000;
    pub const WDOG: usize = 0x5b00_4000;
    pub const GPIO: usize = 0x5003_c034;
    pub const UART: usize = 0x5b01_0000;
    pub const ADC: usize = 0x5900_4000;
    pub const ID: usize = 0x0fe0_8048;
    pub const TEMP: usize = 0x5000_4088;
    /// CLKEN0: the pins, the watchdog, its oscillator; CLKEN1: the UART
    pub const CLOCKS: [(usize, u32); 2] = [(0x64, 0x500_2000), (0x68, 0x40_0000)];
    pub const UART_CLOCKS: &[(usize, u32)] = &[(0x128, 1), (0x220, 1)];
    /// TXROUTE, RXROUTE, ROUTEEN from GPIO's start, and the TX bit of the last
    pub const ROUTE: (usize, usize, usize, u32) = (0x4ac, 0x4a4, 0x494, 1 << 4);
    /// FRAMECFG, CLKDIV, CMD, RXDATA, TXDATA, STATUS, IF, IEN, SYNCBUSY
    pub const U: [usize; 9] = [0x14, 0x30, 0x38, 0x3c, 0x44, 0x48, 0x4c, 0x50, 0x54];
}

#[cfg(feature = "simg301")]
mod board {
    use super::*;
    pub const BOARD: &str = "simg301";
    /// The LED's pin and the level that lights it; the button's, low while pressed
    pub const LED: (u8, bool) = (PD + 3, true);
    pub const BUTTON: Option<u8> = None;
    /// The UART's pins, and one that is held high from the start for the board's own sake
    pub const TX: u8 = PB + 2;
    pub const RX: u8 = PB;
    pub const HIGH: Option<u8> = None;
    pub const PINS: [u16; 4] = [0x1ff, 0xf, 0xff, 0x7f];
    pub const IRQS: usize = 0x5a;
    pub const UART_IRQ: u16 = 0x11;
    // The parts: the clocks, the watchdog, the pins, the UART (EUSART0) and the ADC, where they start
    pub const CMU: usize = 0x5080_4000;
    pub const WDOG: usize = 0x5020_4000;
    pub const GPIO: usize = 0x5083_c034;
    pub const UART: usize = 0x5020_8000;
    pub const ADC: usize = 0x5000_4000;
    pub const ID: usize = 0x1fe0_8118;
    pub const TEMP: usize = 0xb300_8088;
    /// CLKEN0: the pins, the watchdog, its oscillator, the backup RAM; CLKEN1: the UART
    pub const CLOCKS: [(usize, u32); 2] = [(0x64, 0x1500_2000), (0x68, 0x40_0000)];
    pub const UART_CLOCKS: &[(usize, u32)] = &[(0x128, 1), (0x220, 1)];
    /// TXROUTE, RXROUTE, ROUTEEN from GPIO's start, and the TX bit of the last
    pub const ROUTE: (usize, usize, usize, u32) = (0x480, 0x478, 0x468, 1 << 4);
    /// FRAMECFG, CLKDIV, CMD, RXDATA, TXDATA, STATUS, IF, IEN, SYNCBUSY
    pub const U: [usize; 9] = [0x14, 0x30, 0x38, 0x3c, 0x44, 0x48, 0x4c, 0x50, 0x54];
}
use board::{ADC, CMU, GPIO, HIGH, PINS, ROUTE, RX, TX, U, UART, WDOG};
pub use board::{BOARD, BUTTON, IRQS, LED, UART_IRQ};

pub const FW: &str = "fw-efr32";
pub const HZ: u32 = if cfg!(feature = "simg301") { 38_000_000 } else { 20_000_000 };
const PARTS_HZ: u32 = if cfg!(feature = "simg301") { 38_000_000 } else { 19_000_000 };
/// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
pub const A_PIN: &str = "PC0";
pub const ANALOG_PINS: &str = "any free pin";

/// What is written to these addresses beside a register's own sets bits in it, or clears them
const SET: usize = 0x1000;
const CLEAR: usize = 0x2000;

pub fn clocks() {
    #[cfg(not(feature = "simg301"))]
    r(CMU + 0x70).write(1); // said, not assumed: what ran before may have left the core on another oscillator
    for (at, bits) in board::CLOCKS {
        r(CMU + SET + at).write(bits);
    }
}

// ---- the watchdog, on the chip's own 1 kHz: some four seconds

pub fn dog_start() {
    r(CMU + 0x200).write(3);
    r(WDOG + 4).write(0);
    r(WDOG + 8).write(9 << 16);
    r(WDOG + 4).write(1);
}
pub fn dog_feed() {
    if !r(WDOG + 0x24).has(1) {
        r(WDOG + 0xc).write(1);
    }
}
pub fn restart() -> ! {
    cortex_m::peripheral::SCB::sys_reset()
}

pub fn uid(out: &mut [u8; 16]) -> usize {
    out[..4].copy_from_slice(&r(board::ID + 4).read().to_be_bytes());
    out[4..8].copy_from_slice(&r(board::ID).read().to_be_bytes());
    8
}

// ---- pins, by the chip's names for them: PA0, PD3

pub fn pin_number(name: &str) -> Option<u8> {
    let port = name.strip_prefix('P')?.as_bytes().first()?.wrapping_sub(b'A');
    let n: u8 = name.get(2..)?.parse().ok().filter(|n| *n < 16)?;
    let there = PINS.get(port as usize)? >> n & 1 == 1 && !(port == 0 && (n == 1 || n == 2)); // PA1, PA2: the debug port
    let n = 16 * port + n;
    (there && ![TX, RX, LED.0].contains(&n) && HIGH != Some(n)).then_some(n)
}
/// A register of a pin's port
fn port(n: u8, register: usize) -> usize {
    GPIO + 0x30 * (n as usize >> 4) + register
}
const DOUT: usize = 0xc;
const DIN: usize = 0x10;
const IN: u32 = 1;
const IN_PULL: u32 = 2;
const OUT: u32 = 4;

/// The pin's four bits of its port's mode
fn mode_of(n: u8) -> (Reg, u8) {
    (r(port(n, if n & 15 < 8 { 0 } else { 8 })), 4 * (n & 7))
}
fn mode(n: u8, v: u32) {
    let (register, at) = mode_of(n);
    register.modify(|was| was & !(15 << at) | v << at);
}
pub fn pin_mode(n: u8, out: bool, pull: Pull) {
    if !out && pull != Pull::None {
        pin_write(n, pull == Pull::Up); // the level of an input is its pull's way
    }
    mode(n, if out { OUT } else if pull == Pull::None { IN } else { IN_PULL });
}
pub fn pin_is_output(n: u8) -> bool {
    let (register, at) = mode_of(n);
    register.read() >> at & 15 == OUT
}
pub fn pin_write(n: u8, high: bool) {
    r(port(n, DOUT) + if high { SET } else { CLEAR }).write(1 << (n & 15));
}
pub fn pin_read(n: u8) -> bool {
    r(port(n, DIN)).has(1 << (n & 15))
}

// ---- the UART, the kit's serial port

const FRAMECFG: Reg = r(UART + U[0]);
const CLKDIV: Reg = r(UART + U[1]);
const CMD: Reg = r(UART + U[2]);
const RXDATA: Reg = r(UART + U[3]);
const TXDATA: Reg = r(UART + U[4]);
const STATUS: Reg = r(UART + U[5]);
const IF: Reg = r(UART + U[6]);
const IEN: Reg = r(UART + U[7]);
const SYNCBUSY: Reg = r(UART + U[8]);
const BROKEN: u32 = 1 << 9; // IF: a frame without its stop bit

fn baud(baud: u32) {
    // clock / (16 x baud) - 1, with eight fractional bits
    CLKDIV.write((256 / 16 * PARTS_HZ as u64 / baud as u64) as u32 - 256 & 0x7f_fff8);
    while SYNCBUSY.read() != 0 {}
}

pub fn uart_start() {
    if let Some(n) = HIGH {
        pin_write(n, true);
        mode(n, OUT);
    }
    pin_write(TX, true); // idle high
    mode(TX, OUT);
    pin_write(RX, true); // with a pull-up, for a line nobody drives
    mode(RX, IN_PULL);
    // A route: the port in the low bits, the pin from bit 16
    let (tx, rx, enable, on) = ROUTE;
    let gpio = GPIO & !0xfff;
    r(gpio + tx).write(TX as u32 >> 4 | (TX as u32 & 15) << 16);
    r(gpio + rx).write(RX as u32 >> 4 | (RX as u32 & 15) << 16);
    r(gpio + enable).write(on);
    for (at, v) in board::UART_CLOCKS {
        r(CMU + at).write(*v);
    }
    r(UART + 4).write(0); // EN
    r(UART + 8).write(0); // CFG0: 16 samples a bit
    FRAMECFG.write(0x1002); // 8N1
    r(UART + 4).write(1);
    #[cfg(feature = "simg301")]
    speed::start();
    #[cfg(not(feature = "simg301"))]
    baud(115_200);
    CMD.write(1 | 1 << 2); // both ways
    while SYNCBUSY.read() != 0 {}
    IEN.write(1 << 2);
}
pub fn uart_ready() -> bool {
    STATUS.has(1 << 6)
}
pub fn uart_send(c: u8) {
    TXDATA.write(c as u32);
}
/// "Sent" is up only once something has been: a restart is always asked for on the line, and answered
pub fn uart_sent() -> bool {
    STATUS.has(1 << 5)
}
pub fn uart_interrupt(took: impl Fn(u8)) {
    while STATUS.has(1 << 7) {
        let c = RXDATA.read() as u8;
        #[cfg(feature = "simg301")]
        speed::came(c);
        took(c);
    }
    #[cfg(feature = "simg301")]
    if IF.has(BROKEN) {
        speed::broken();
    }
    r(UART + U[6] + CLEAR).write(1 << 2 | BROKEN);
}

#[cfg(feature = "simg301")]
pub(crate) use speed::uart_garbled;

/// A Series 3 kit's J-Link runs the chip's side of its serial port at a speed of the kit's own setting, whatever the computer
/// asks for: 115200 baud on one kit, 1 Mbaud on another. So the speed is found from what comes in: a burst that ends without a
/// line end and has bytes no text has, or broken frames, came at the other speed. The line that told it is lost. The speed
/// found is kept in the chip's backup RAM (its last word), which outlives a restart and another program.
#[cfg(feature = "simg301")]
mod speed {
    use super::{baud, r, Reg};
    use core::sync::atomic::{AtomicU32, AtomicU8, Ordering::Relaxed};
    const NOW: Reg = r(0x5087_807c);
    const FAST: u32 = 1_000_000;
    static LAST: AtomicU32 = AtomicU32::new(0); // when something came, in milliseconds
    static COUNT: AtomicU32 = AtomicU32::new(0);
    static WHAT: AtomicU8 = AtomicU8::new(0);
    const ODD: u8 = 1; // a byte no text has
    const ENDED: u8 = 2; // the last was a line's end
    const BAD: u8 = 4; // a broken frame
    const TEXT: u8 = 8; // the first was not a zero

    pub fn start() {
        if NOW.read() != FAST {
            NOW.write(115_200);
        }
        baud(NOW.read());
    }
    /// These two from the UART's interrupt
    pub fn came(c: u8) {
        let n = COUNT.load(Relaxed);
        let ended = c == b'\n' || c == b'\r';
        let mut what = WHAT.load(Relaxed) & !ENDED;
        what |= if ended { ENDED } else { 0 } | if n == 0 && c != 0 { TEXT } else { 0 };
        if c >= 0x7f || c < 0x20 && !ended && c != b'\t' {
            what |= ODD;
        }
        WHAT.store(what, Relaxed);
        COUNT.store(n + 1, Relaxed);
        LAST.store(crate::ms(), Relaxed);
    }
    pub fn broken() {
        WHAT.store(WHAT.load(Relaxed) | BAD, Relaxed);
    }
    /// Did a burst that has just ended come at the wrong speed? It has been changed then, and what came is no line.
    pub(crate) fn uart_garbled() -> bool {
        critical_section::with(|_| {
            let (n, what) = (COUNT.load(Relaxed), WHAT.load(Relaxed));
            if n == 0 && what & BAD == 0 || crate::ms().wrapping_sub(LAST.load(Relaxed)) < 20 {
                return false;
            }
            COUNT.store(0, Relaxed);
            WHAT.store(0, Relaxed);
            // a zero alone is a break or a glitch, as when the kit's port is opened, not a line
            let wrong = n > 0 && !(n == 1 && what & TEXT == 0) && (what & BAD != 0 || what & (ODD | ENDED) == ODD);
            if wrong {
                NOW.write(if NOW.read() == FAST { 115_200 } else { FAST });
                baud(NOW.read());
            }
            wrong
        })
    }
}

/// The chip's temperature, in tenths of a degree. The energy management unit measures it by itself, in quarters of a kelvin.
pub fn temperature() -> i32 {
    (r(board::TEMP).read() & 0x7ff) as i32 * 10 / 4 - 2732
}

// ---- the ADC

/// A pin as its input, or a quarter of the supply
const SUPPLY: u32 = 1 << 12;
const REF_OWN: u32 = 0;
const REF_SUPPLY: u32 = 3;

/// One conversion in the single queue, through a gain of a half, against a reference of so many millivolts
#[cfg(not(feature = "simg301"))]
fn sample(input: u32, reference: u32, mv: u32) -> u32 {
    const EN: usize = ADC + 4;
    const DONE: u32 = 1 << 9;
    let off = || {
        r(EN + CLEAR).write(1);
        #[cfg(feature = "efr32mg24")]
        while r(EN).has(2) {} // until then the next write to it is a bus fault
    };
    off();
    r(ADC + 8).write(PARTS_HZ / 1_000_000 << 16); // CTRL: clocks in a microsecond, for its warming up
    r(ADC + 0x48).write(reference << 16 | 0x1000_1000); // CFG
    // The factory's gain for this setting: 13 bits of it, and the top three as one. And the offset, in steps of the range /
    // 2^19: the factory's, told for 1.25 V in steps four times as large, and 81920 the part has by its way of working with
    // two samples to a result
    let gain = (r(0x0fe0_8180).read() & 0xffff) as i32;
    let own = r(0x0fe0_818c).read() as i16 as i32;
    let offset = ((((own * 4 * 1250 / mv as i32 + 81920 + 524288) as i64 * gain as i64) >> 15) as i32) - 524288;
    r(ADC + 0x50).write((gain as u32 & 0x1fff) << 18 | (gain as u32 >> 15) << 31 | -offset as u32 & 0x3_ffff); // SCALE
    r(ADC + 0x54).write(PARTS_HZ.div_ceil(5_000_000) - 1); // SCHED: 5 MHz at most with this gain
    r(ADC + 0x70).write(0); // 12 bits, to the right
    r(EN + SET).write(1);
    r(ADC + 0x98).write(input | 1); // against ground
    let mut sum = 0;
    for i in 0..9 {
        r(ADC + 0x24 + CLEAR).write(DONE); // the FIFO's own flag still tells of the result before for a moment
        r(ADC + 0xc).write(1);
        while !r(ADC + 0x24).has(DONE) || !r(ADC + 0x14).has(1 << 8) {}
        let v = r(ADC + 0x74).read() & 0xfff;
        sum += if i > 0 { v } else { 0 };
    }
    off();
    sum * mv / (4 * 4095)
}

/// The first entry of its scan table, 16 readings averaged, through a gain of a half: 65536 is twice the reference
#[cfg(feature = "simg301")]
fn sample(input: u32, reference: u32) -> u32 {
    const EN: usize = ADC + 4;
    r(EN + CLEAR).write(1); // the table and the settings change only while it is off
    while r(EN).has(2) {}
    r(ADC + 8).write(PARTS_HZ / 1_000_000 << 15 | 3 << 5 | reference << 22);
    r(ADC + 0x50).write(0x200_103c);
    r(ADC + 0x70).write(0);
    r(ADC + 0x80).write(input);
    r(EN + SET).write(1);
    r(ADC + 0xc).write(1 << 25); // its FIFO emptied
    while r(ADC + 0x14).has(1 << 15) {}
    r(ADC + 0x18).write(1);
    r(ADC + 0xc).write(1 << 3);
    while !r(ADC + 0x78).has(0x1f) {}
    let v = r(ADC + 0x74).read() & 0xffff;
    r(EN + CLEAR).write(1);
    v
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name)?;
    let input = (8 + (n as u32 >> 4)) << 12 | (n as u32 & 15) << 8;
    r(CMU + SET + 0x64).write(1 << 10);
    // The pin's analog bus to the ADC: one for the even and one for the odd pins of A, of B, and of C and D together
    let bus = r((GPIO & !0xfff) + 0x320 + 4 * (n as usize >> 4).min(2));
    let bit = 1 << (16 * (n & 1));
    #[cfg(not(feature = "simg301"))]
    let mv = {
        bus.set(bit);
        // against the chip's own 1.21 V; what is above its 2.42 V, against the supply
        let v = sample(input, REF_OWN, 1210);
        if v > 2400 {
            sample(input, REF_SUPPLY, 4 * sample(SUPPLY, REF_OWN, 1210))
        } else {
            v
        }
    };
    #[cfg(feature = "simg301")]
    let mv = {
        // against the supply, and a quarter of that against the chip's own 1.21 V. A gain that would do it in one is a tenth
        // off without the factory's trim, which is behind the security core
        let supply = sample(SUPPLY, REF_OWN) * 9680 >> 16;
        bus.set(bit);
        sample(input, REF_SUPPLY) * supply >> 15
    };
    bus.clear(bit);
    Some(mv)
}
