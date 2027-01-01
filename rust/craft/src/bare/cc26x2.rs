// SPDX-License-Identifier: Apache-2.0
//! TI's CC2652 on a LaunchPad. The core runs at 48 MHz from the chip's own oscillator, as its boot leaves it.
use super::{r, r16, r8, wait_us, Reg};
use crate::Pull;

pub const BOARD: &str = "cc2652";
pub const FW: &str = "fw-cc26x2";
pub const HZ: u32 = 48_000_000;
/// The green LED and the level that lights it; the button BTN-1, low while pressed
pub const LED: (u8, bool) = (7, true);
pub const BUTTON: Option<u8> = Some(13);
/// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
pub const A_PIN: &str = "DIO23";
pub const ANALOG_PINS: &str = "DIO23 to DIO30";
/// The UART's, to the XDS110's serial port
const TX: u8 = 3;
const RX: u8 = 2;
pub const IRQS: usize = 0x26 - 1;
pub const UART_IRQ: u16 = 5;

// ---- the chip's configuration, which its boot ROM reads from the end of the flash. A bit left up is "the usual"

const UNLOCK: u32 = 0xc5;
#[used]
#[unsafe(link_section = ".ccfg")]
static CCFG: [u32; 22] = {
    let mut c = [!0; 22];
    c[1] = 0xffff_0010; // MODE_CONF_1: how the crystal starts
    c[2] = 0x0058_ffff; // SIZE_AND_DIS_FLAGS: this is 88 bytes long
    c[3] = MODE_CONF;
    c[12] = 0x00ff_ffff; // BL_CONFIG: the ROM's serial boot loader stays off, also by a pin
    c[14] = 0xffff_ff00; // CCFG_TI_OPTIONS
    // The debug port open: without this it closes at the next start, and only a full erase opens the chip again
    c[15] = 0xff00_0000 | UNLOCK << 16 | UNLOCK << 8;
    c[16] = 0xff00_0000;
    c[17] = 0; // IMAGE_VALID_CONF: the vector table's address, where the ROM starts the program
    c
};
/// The DC/DC converter in use, the crystals of a LaunchPad: 48 MHz and 32.768 kHz
const MODE_CONF: u32 = 0xf3bb_ff3a;

/// What the factory measured of this chip, into its analog parts: TI's SetupTrimDevice(), for the configuration above. Its long
/// parts are in the chip's ROM.
fn trim() {
    const FLASH_CFG: Reg = r(0x4003_0024);
    const RESETCTL: Reg = r(0x4009_0028);
    // SAFETY: the ROM's table of tables, and in it the functions of the setup
    let rom = |i: usize| unsafe { *(*((0x1000_0180 + 28 * 4) as *const *const usize)).add(i) };
    let one = |i, a: u32| {
        // SAFETY: TI's header gives these functions one argument, or none, which one more does not disturb
        unsafe { core::mem::transmute::<usize, unsafe extern "C" fn(u32)>(rom(i))(a) }
    };
    FLASH_CFG.clear(1 << 1); // the flash may stand by
    one(18, 0); // the cache
    if r(0x4009_400c).has(1) {
        r(0x400c_a404).write(0x0100_0100); // the DC/DC converter on the chip's own oscillator, until the crystal runs
        r16(0x400c_a000).read();
        one(0, MODE_CONF);
        let revision = match r(0x5000_131c).read() {
            0xffff_ffff => 0,
            v => v,
        };
        // SAFETY: as above, with two
        unsafe { core::mem::transmute::<usize, unsafe extern "C" fn(u32, u32)>(rom(1))(revision, MODE_CONF) };
        let bias = r(0x5000_140c).read();
        r8(0x400c_b00e).write((bias >> 12 & 0x3f) as u8);
        r8(0x4008_620c + if bias & 0x100 != 0 { 0x10 } else { 0x20 }).write(0x40);
        r16(0x400c_b06a).write((0x38 << 8 | (bias >> 9 & 7) << 3) as u16);
        one(2, MODE_CONF);
        // The sensor controller's side to "power down, active", a step at a time: low power, active, power down
        const REQUEST: Reg = r(0x400c_6000);
        loop {
            let now = REQUEST.read();
            while r(0x400c_6004).read() != now {}
            if now == 2 {
                break;
            }
            REQUEST.write(match now {
                3 => 1,
                1 => 0,
                _ => 2,
            });
        }
        FLASH_CFG.set(1 << 5); // the clock of its fuses
    }
    r(0x4008_218c).write(0);
    r(0x4003_2048).modify(|v| v & !0x0fff_0000 | 0x139 << 16); // the flash's time to wake
    let v = RESETCTL.read();
    if v >> 12 & 3 == 1 {
        let v = v & !0x0303_0010;
        RESETCTL.write(v | 0x2_0000);
        RESETCTL.write(v);
    }
    while r(0x4003_4000).has(1 << 3) {} // the cache's change of mode
}

pub fn clocks() {
    trim();
    // The power domains of the pins and the UART on, then their clocks
    r(0x4008_212c).set(6);
    while r(0x4008_2140).read() & 6 != 6 {}
    r(0x4008_2048).write(1);
    r(0x4008_206c).write(1);
    r(0x4008_2028).write(1);
    while !r(0x4008_2028).has(2) {}
    r(0x4009_5000).write(3); // the battery monitor, which has the thermometer
}

// ---- the watchdog counts down twice, two seconds each: the first time it would give an interrupt (left off), the second it
// restarts. It stops while a debugger holds the core

const fn wdt(register: usize) -> Reg {
    r(0x4008_0000 + register)
}
const LOCK: Reg = wdt(0xc00);
const KEY: u32 = 0x1acc_e551;
const LOAD: u32 = 2 * HZ / 32;

pub fn dog_start() {
    LOCK.write(KEY);
    wdt(0).write(LOAD);
    wdt(0x418).write(1 << 8);
    wdt(8).write(3);
    LOCK.write(0);
}
pub fn dog_feed() {
    LOCK.write(KEY);
    wdt(0xc).write(1);
    wdt(0).write(LOAD);
    LOCK.write(0);
}

/// A restart of the whole chip, not of the core alone. After a debugger has been on it, its JTAG part stays powered until a
/// reset by the pin, and the boot ROM would then wait for the debugger: the program starts itself again.
pub fn restart() -> ! {
    cortex_m::interrupt::disable();
    if !r(0x4009_0014).has(1 << 2) {
        r(0x4009_0028).set(1 << 31);
        loop {}
    }
    r(0xe000_e010).write(0); // SysTick
    uart(0x30).write(0);
    for i in 0..2 {
        r(0xe000_e180 + 4 * i).write(!0);
        r(0xe000_e280 + 4 * i).write(!0);
    }
    r(0xe000_ed04).write(1 << 25); // its interrupt, if one waits
    DOE.write(0);
    for n in 0..=30 {
        config(n).write(NO_PULL);
    }
    // SAFETY: the program's own vector table, which starts with its stack and its start
    unsafe { cortex_m::asm::bootload(r(0xe000_ed08).read() as *const u32) }
}

/// The IEEE 802.15.4 address the factory gave the chip
pub fn uid(out: &mut [u8; 16]) -> usize {
    out[..4].copy_from_slice(&r(0x5000_12f4).read().to_be_bytes());
    out[4..8].copy_from_slice(&r(0x5000_12f0).read().to_be_bytes());
    8
}

// ---- pins, by the chip's names for them: DIO0 to DIO30

const DOE: Reg = r(0x4002_20d0);
const INPUT: u32 = 1 << 29;
const NO_PULL: u32 = 3 << 13;

/// What a pin is for, and how: the low bits say which part of the chip has it, 0 for none
fn config(n: u8) -> Reg {
    r(0x4008_1000 + 4 * n as usize)
}
pub fn pin_number(name: &str) -> Option<u8> {
    let n: u8 = name.strip_prefix("DIO")?.parse().ok()?;
    (n <= 30 && ![TX, RX, LED.0].contains(&n)).then_some(n)
}
pub fn pin_mode(n: u8, out: bool, pull: Pull) {
    if !out {
        DOE.clear(1 << n);
    }
    config(n).write(INPUT | if out { NO_PULL } else { [NO_PULL, 2 << 13, 1 << 13][pull as usize] });
    if out {
        DOE.set(1 << n);
    }
}
pub fn pin_is_output(n: u8) -> bool {
    DOE.has(1 << n)
}
pub fn pin_write(n: u8, high: bool) {
    r(if high { 0x4002_2090 } else { 0x4002_20a0 }).write(1 << n);
}
pub fn pin_read(n: u8) -> bool {
    r(0x4002_20c0).has(1 << n)
}

// ---- the UART

const fn uart(register: usize) -> Reg {
    r(0x4000_1000 + register)
}
const FR: Reg = uart(0x18);

pub fn uart_start() {
    const DIVIDER: u32 = (HZ * 4 + 115_200 / 2) / 115_200; // 64ths of clock / (16 x baud)
    uart(0x30).write(0);
    uart(0x24).write(DIVIDER >> 6);
    uart(0x28).write(DIVIDER & 63);
    uart(0x2c).write(0x70); // 8N1, with its FIFOs
    uart(0x34).write(0x10);
    uart(0x44).write(0xfff);
    uart(0x38).write(0x50); // told when half full, or of a pause after some bytes
    uart(0x30).write(0x301);
    config(TX).write(0x10 | NO_PULL);
    config(RX).write(0xf | 2 << 13 | INPUT);
}
pub fn uart_ready() -> bool {
    !FR.has(1 << 5)
}
pub fn uart_send(c: u8) {
    uart(0).write(c as u32);
}
pub fn uart_sent() -> bool {
    !FR.has(1 << 3)
}
pub fn uart_interrupt(took: impl Fn(u8)) {
    uart(0x44).write(0x50);
    while !FR.has(1 << 4) {
        let v = uart(0).read();
        if v & 0xf00 == 0 {
            took(v as u8);
        }
    }
}

/// The chip's temperature, in tenths of a degree: whole degrees.
pub fn temperature() -> i32 {
    ((r(0x4009_5030).read() << 15) as i32 >> 23) * 10
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts: against the chip's own reference of 4.3 V, with the
/// factory's corrections.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name).filter(|n| *n >= 23)?;
    // The analog parts have a register's bits set and cleared at addresses of their own beside it
    const SET: usize = 0x10;
    const CLEAR: usize = 0x20;
    const MUX: usize = 0x400c_b003;
    const CONVERTER: usize = 0x400c_b008;
    const REFERENCE: usize = 0x400c_b00a;
    const CLOCK: Reg = r(0x400c_6050);
    const fn queue(register: usize) -> Reg {
        r(0x400c_9000 + register)
    }
    let was = config(n).read();
    config(n).write(NO_PULL); // the pin's pull does nothing meanwhile
    r8(MUX + SET).write(1 << (n - 23));
    r8(REFERENCE + SET).write(1);
    CLOCK.write(1);
    while !CLOCK.has(2) {}
    queue(0x10).write(0x3f01); // started by the program alone; on
    r8(CONVERTER + SET).write(9 << 3); // samples for 170 us
    for _ in 0..4 {
        r8(CONVERTER + SET).write(3); // the chip may miss the first write: TI's library does the same
    }
    wait_us(10);
    let mut sum = 0;
    for i in 0..5 {
        queue(0x1c).write(1);
        while queue(0x14).has(1) {}
        let v = (queue(0x18).read() & 0xfff) as i32;
        sum += if i > 0 { v } else { 0 };
    }
    r8(CONVERTER + CLEAR).write(0x7b);
    r8(REFERENCE + CLEAR).write(1);
    queue(0x10).write(0x3f03); // what is left in its queue goes
    queue(0x10).write(0);
    CLOCK.write(0);
    r8(MUX + CLEAR).write(0xff);
    config(n).write(was);
    let gain = (r(0x5000_135c).read() & 0xffff) as i32;
    let offset = r(0x5000_1368).read() as i8 as i32;
    let v = ((sum / 4 + offset) * gain + 16384) / 32768;
    Some(v.clamp(0, 4095) as u32 * 4300 / 4095)
}
