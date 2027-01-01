// SPDX-License-Identifier: Apache-2.0
//! ST's NUCLEO-WL33CC1 (STM32WL33CC). Everything runs at 64 MHz from the chip's own oscillator, the UART's baud rate counts a
//! fixed 16 MHz beside it.
use super::{r, wait_us, Reg};
use crate::Pull;

pub const BOARD: &str = "nucleo_wl33cc1";
pub const FW: &str = "fw-stm32wl3";
pub const HZ: u32 = 64_000_000;
/// The LED LD2 and the level that lights it; the button B1, low while pressed
pub const LED: (u8, bool) = (PB + 4, false);
pub const BUTTON: Option<u8> = Some(0);
/// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
pub const A_PIN: &str = "PB0";
pub const ANALOG_PINS: &str = "PB0 to PB3, PB5";
const PB: u8 = 16;
/// Not for programs: the LED, the UART and the debug port
const TAKEN: &[u8] = &[PB + 4, 1, 15, 2, 3];
/// The interrupts of the chip, all of them, and the UART's
pub const IRQS: usize = 32;
pub const UART_IRQ: u16 = 8;

const RCC_CR: Reg = r(0x4840_0000);
const RCC_CFGR: Reg = r(0x4840_0008);
const RCC_CIFR: Reg = r(0x4840_001c);
const RCC_APB0RSTR: Reg = r(0x4840_0034);
const RCC_AHBENR: Reg = r(0x4840_0050);
const RCC_APB0ENR: Reg = r(0x4840_0054);
const RCC_APB1ENR: Reg = r(0x4840_0058);

pub fn clocks() {
    // After reset the system runs at a quarter of the 64 MHz: a wait state for the flash first, then the whole of it
    r(0x4000_1004).modify(|v| v & !0x30 | 1 << 4); // FLASH_CONFIG
    RCC_CFGR.clear(0xe0); // CLKSYSDIV
    while RCC_CFGR.has(0x700) {}
    r(0x4850_0000).clear(0x10); // PWR_CR1.APC: pulls come from the ports, not from PWR (as they do at the start)
    RCC_AHBENR.set(3 << 2); // the ports A and B
    RCC_AHBENR.read();
}

// ---- the watchdog, on the slow clock from the chip's own 24 to 49 kHz: some four seconds

const IWDG_KR: Reg = r(0x4000_3000);

pub fn dog_start() {
    RCC_CR.set(1 << 2); // LSI
    while !RCC_CR.has(1 << 3) {}
    RCC_CFGR.modify(|v| v & !0x1_8000 | 2 << 15);
    RCC_APB0ENR.set(1 << 14 | 1 << 15); // it, and the part that stops it with the core
    RCC_APB0ENR.read();
    // A system reset leaves the watchdog as it was, even stuck from writes made before its clock ran: it is reset by
    // itself, which takes two periods of the slow clock
    RCC_CIFR.write(1 << 8);
    RCC_APB0RSTR.set(1 << 14);
    RCC_APB0RSTR.clear(1 << 14);
    while !RCC_CIFR.has(1 << 8) {}
    RCC_CIFR.write(1 << 8);
    r(0x4000_8004).set(1 << 14); // it waits while a debugger has stopped the core
    IWDG_KR.write(0xcccc);
    IWDG_KR.write(0x5555);
    r(0x4000_3004).write(3); // PR: about a thousandth of a second a step
    r(0x4000_3008).write(4000 - 1);
    while r(0x4000_300c).has(3) {}
    dog_feed();
}
pub fn dog_feed() {
    IWDG_KR.write(0xaaaa);
}
pub fn restart() -> ! {
    cortex_m::peripheral::SCB::sys_reset()
}

pub fn uid(out: &mut [u8; 16]) -> usize {
    for i in 0..2 {
        out[4 * i..4 * i + 4].copy_from_slice(&r(0x1000_1ef0 + 4 * i).read().to_le_bytes());
    }
    8
}

// ---- pins, by the chip's names for them: PA0, PB13

pub fn pin_number(name: &str) -> Option<u8> {
    let port = match *name.strip_prefix('P')?.as_bytes().first()? {
        b'A' => 0,
        b'B' => PB,
        _ => return None,
    };
    let n: u8 = name.get(2..)?.parse().ok().filter(|n| *n < 16)?;
    (!TAKEN.contains(&(port + n))).then_some(port + n)
}
fn port(n: u8, register: usize) -> Reg {
    r(0x4800_0000 + 0x10_0000 * (n as usize >> 4) + register)
}
/// Two bits of a pin in MODER, OSPEEDR or PUPDR
fn two(n: u8, register: usize, v: u32) {
    let at = 2 * (n & 15);
    port(n, register).modify(|was| was & !(3 << at) | v << at);
}
const MODER: usize = 0;
const OSPEEDR: usize = 8;
const PUPDR: usize = 0xc;

pub fn pin_mode(n: u8, out: bool, pull: Pull) {
    two(n, PUPDR, [0, 1, 2][pull as usize]);
    two(n, MODER, out as u32);
}
pub fn pin_is_output(n: u8) -> bool {
    port(n, MODER).read() >> (2 * (n & 15)) & 3 == 1
}
pub fn pin_write(n: u8, high: bool) {
    port(n, 0x18).write(1 << ((n & 15) + if high { 0 } else { 16 }));
}
pub fn pin_read(n: u8) -> bool {
    port(n, 0x10).has(1 << (n & 15))
}

// ---- the UART: USART1 on PA1 (TX) and PA15 (RX), the ST-LINK's serial port

const CR1: Reg = r(0x4100_4000);
const ISR: Reg = r(0x4100_401c);
const ICR: Reg = r(0x4100_4020);

pub fn uart_start() {
    RCC_APB1ENR.set(1 << 10);
    RCC_APB1ENR.read();
    CR1.write(0);
    r(0x4100_4004).write(0);
    r(0x4100_4008).write(0);
    r(0x4100_402c).write(0); // PRESC
    r(0x4100_400c).write((16_000_000 + 115_200 / 2) / 115_200); // BRR
    for n in [1u8, 15] {
        let (half, at) = (n as usize >> 3, 4 * (n & 7));
        two(n, OSPEEDR, 3);
        port(n, 0x20 + 4 * half).modify(|v| v & !(15 << at) | 1 << at);
        two(n, MODER, 2);
    }
    CR1.write(1 << 29 | 1 << 5 | 1 << 3 | 1 << 2 | 1); // its FIFO, an interrupt for what came, both ways, on
}
pub fn uart_ready() -> bool {
    ISR.has(1 << 7)
}
pub fn uart_send(c: u8) {
    r(0x4100_4028).write(c as u32);
}
pub fn uart_sent() -> bool {
    ISR.has(1 << 6)
}
pub fn uart_interrupt(took: impl Fn(u8)) {
    loop {
        let flags = ISR.read(); // those of the byte about to be read
        if flags & 1 << 5 == 0 {
            break;
        }
        let c = r(0x4100_4024).read() as u8;
        if flags & 1 << 1 != 0 {
            ICR.write(1 << 1 | 1 << 2); // not a byte: the debugger moves the line when its port is opened
        } else {
            took(c);
        }
    }
    ICR.write(1 << 3 | 1 << 2);
}

// ---- the ADC: ST's gain and offset for the chip, 16 samples averaged

const ADC_CTRL: Reg = r(0x4100_6008);
const ADC_IRQ_STATUS: Reg = r(0x4100_604c);

/// 16 bits: 65536 is the end of the input's range
fn sample(input: u32) -> u32 {
    if !RCC_APB1ENR.has(1 << 4) {
        RCC_APB1ENR.set(1 << 4 | 1 << 5);
        RCC_APB1ENR.read();
        // a calibration word, or the plain gain
        let trim = |at: usize, gain: u32| match r(at).read() {
            0xffff_ffff => gain,
            w => w & 0xfff | (w >> 12 & 0xff) << 12,
        };
        r(0x4100_6004).write(0xea_9803); // CONF: 16 MHz / 140, until it is stopped: the averager needs 16
        r(0x4100_601c).write(4 << 3 | 4); // DS_CONF: 16 samples to 16 bits
        r(0x4100_6014).write(0xffff); // SWITCH: every input on the 3.6 V range
        r(0x4100_6028).write(trim(0x1000_1e20, 0x555)); // COMP_1: single positive, 3.6 V
        r(0x4100_602c).write(trim(0x1000_1e1c, 0x555)); // COMP_2: single negative, 3.6 V
        r(0x4100_6030).write(trim(0x1000_1e08, 0xfff)); // COMP_3: single positive, 1.2 V, the temperature sensor's
        r(0x4100_6038).write(0x1008); // COMP_SEL
        r(0x4100_6050).write(0);
        ADC_CTRL.write(1);
        wait_us(20);
    }
    r(0x4100_6020).write(input); // SEQ_1
    ADC_IRQ_STATUS.write(0x3f);
    ADC_CTRL.set(2);
    let mut n = 0;
    while !ADC_IRQ_STATUS.has(2) && n < 100_000 {
        n += 1;
    }
    let v = r(0x4100_6044).read() & 0xffff;
    ADC_CTRL.set(4);
    wait_us(10); // before the next start, the manual says
    if n < 100_000 {
        v
    } else {
        0
    }
}

/// The chip's temperature, in tenths of a degree.
pub fn temperature() -> i32 {
    let word = |at: usize| r(at).read() as i32;
    (sample(13) >> 4) as i32 - word(0x1000_1e60) + word(0x1000_1e5c) // ST's point at 30 degrees
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name)?;
    let input = [(PB + 2, 0), (PB, 1), (PB + 3, 4), (PB + 1, 5), (PB + 5, 7)].iter().find(|(pin, _)| *pin == n)?.1;
    let mode = port(n, MODER).read() >> (2 * (n & 15)) & 3;
    let pull = port(n, PUPDR).read() >> (2 * (n & 15)) & 3;
    two(n, PUPDR, 0); // the pin's pull does nothing meanwhile
    two(n, MODER, 3);
    let mv = sample(input) * 3600 / 65536;
    two(n, PUPDR, pull);
    two(n, MODER, mode);
    Some(mv)
}
