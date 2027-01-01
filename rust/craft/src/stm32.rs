// SPDX-License-Identifier: Apache-2.0
//! The boards with an STM32: any with an STM32F042, F072 or L432 on USB, whose ROM takes the next program (DFU), and ST's
//! NUCLEO-G071RB, NUCLEO-H563ZI and NUCLEO-WBA55CG, whose line protocol goes on a UART to their ST-LINK's serial port.
use core::future::Future;
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};

use craftcore::{Craft, Device, Info, Platform, Reply};
#[cfg(not(any(feature = "stm32f042", feature = "stm32f072")))]
use embassy_stm32::adc::Adc;
use embassy_stm32::adc::{AdcChannel, AnyAdcChannel};
use embassy_stm32::wdg::IndependentWatchdog;
use embassy_stm32::{pac, peripherals, rcc, Config};

use crate::link::{block_on, version_text, Chip};

/// The analog inputs by their pins' names
macro_rules! analog {
    ($adc:ident: $($pin:ident)*) => {
        pub type Converter = super::peripherals::$adc;
        pub fn analog(name: &str) -> Option<super::AnyAdcChannel<'static, Converter>> {
            use super::{peripherals, AdcChannel};
            Some(match name {
                // SAFETY: the pin is not the board's own; two takers of the same one is the program's own business
                $(stringify!($pin) => unsafe { peripherals::$pin::steal() }.degrade_adc(),)*
                _ => return None,
            })
        }
    };
}

/// Pin `n` of port `p`, as one number
const fn at(p: u8, n: u8) -> u8 {
    (p - b'A') * 16 + n
}

#[cfg(any(feature = "stm32f042", feature = "stm32f072"))]
mod board {
    use super::{at, rcc, Config};
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = if cfg!(feature = "stm32f042") { "stm32f042" } else { "stm32f072" };
    pub const FW: &str = "fw-stm32";
    /// No LED or button: the board is the user's own
    pub const LED: Option<(u8, bool)> = None;
    pub const BUTTON: Option<(u8, bool)> = None;
    /// Not for programs: USB and the debug port
    pub const TAKEN: &[u8] = &[at(b'A', 11), at(b'A', 12), at(b'A', 13), at(b'A', 14)];
    pub const PORTS: &[u8] = if cfg!(feature = "stm32f042") { b"ABF" } else { b"ABCDEF" };
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PB1";
    pub const ANALOG_PINS: &str = if cfg!(feature = "stm32f042") { "PA0 to PA7, PB0, PB1" } else { "PA0 to PA7, PB0, PB1, PC0 to PC5" };
    #[cfg(feature = "stm32f042")]
    analog!(ADC1: PA0 PA1 PA2 PA3 PA4 PA5 PA6 PA7 PB0 PB1);
    #[cfg(feature = "stm32f072")]
    analog!(ADC1: PA0 PA1 PA2 PA3 PA4 PA5 PA6 PA7 PB0 PB1 PC0 PC1 PC2 PC3 PC4 PC5);
    /// 48 MHz from the chip's own oscillator, kept on the computer's USB frames: no crystal is needed
    pub fn clocks(config: &mut Config) {
        config.rcc.hsi48 = Some(rcc::Hsi48Config { sync_from_usb: true });
        config.rcc.sys = rcc::Sysclk::HSI48;
    }
}

#[cfg(feature = "stm32l432")]
mod board {
    use super::{at, rcc, Config};
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = "stm32l432";
    pub const FW: &str = "fw-stm32l4";
    /// No LED or button: the board is the user's own
    pub const LED: Option<(u8, bool)> = None;
    pub const BUTTON: Option<(u8, bool)> = None;
    /// Not for programs: USB and the debug port
    pub const TAKEN: &[u8] = &[at(b'A', 11), at(b'A', 12), at(b'A', 13), at(b'A', 14)];
    pub const PORTS: &[u8] = b"ABCH";
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PB1";
    pub const ANALOG_PINS: &str = "PA0 to PA7, PB0, PB1";
    analog!(ADC1: PA0 PA1 PA2 PA3 PA4 PA5 PA6 PA7 PB0 PB1);
    /// 80 MHz from a PLL on the chip's 16 MHz oscillator; USB from its 48 MHz one, kept on the computer's frames
    pub fn clocks(config: &mut Config) {
        use rcc::*;
        config.rcc.hsi = true;
        config.rcc.pll = Some(Pll {
            source: PllSource::HSI,
            prediv: PllPreDiv::DIV1,
            mul: PllMul::MUL10,
            divp: None,
            divq: None,
            divr: Some(PllRDiv::DIV2),
        });
        config.rcc.sys = Sysclk::PLL1_R;
        config.rcc.hsi48 = Some(Hsi48Config { sync_from_usb: true });
        config.rcc.mux.clk48sel = mux::Clk48sel::HSI48;
        config.rcc.mux.adcsel = mux::Adcsel::SYS;
    }
}

#[cfg(feature = "nucleo_g071rb")]
mod board {
    use super::{at, rcc, Config};
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = "nucleo_g071rb";
    pub const FW: &str = "fw-stm32g0";
    /// The LED's pin and the level that lights it, the green one; the button's and its level while pressed, the blue one
    pub const LED: Option<(u8, bool)> = Some((at(b'A', 5), true));
    pub const BUTTON: Option<(u8, bool)> = Some((at(b'C', 13), false));
    /// The UART's pins, as the board wires them to its ST-LINK, and their function
    pub const UART: (u8, u8, u8) = (at(b'A', 2), at(b'A', 3), 1);
    pub use super::{pac::USART2 as UART_PAC, peripherals::USART2 as UartPart};
    /// Not for programs: the LED, the UART and the debug port
    pub const TAKEN: &[u8] = &[at(b'A', 5), UART.0, UART.1, at(b'A', 13), at(b'A', 14)];
    pub const PORTS: &[u8] = b"ABCDF";
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PA8";
    pub const ANALOG_PINS: &str = "PA0 to PA7, PB0 to PB2, PB10 to PB12, PC4, PC5";
    analog!(ADC1: PA0 PA1 PA4 PA6 PA7 PB0 PB1 PB2 PB10 PB11 PB12 PC4 PC5);
    /// 64 MHz from a PLL on the chip's own oscillator
    pub fn clocks(config: &mut Config) {
        use rcc::*;
        config.rcc.pll = Some(Pll {
            source: PllSource::HSI,
            prediv: PllPreDiv::DIV1,
            mul: PllMul::MUL8,
            divp: None,
            divq: None,
            divr: Some(PllRDiv::DIV2),
        });
        config.rcc.sys = Sysclk::PLL1_R;
    }
}

#[cfg(feature = "nucleo_h563zi")]
mod board {
    use super::{at, rcc, Config};
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = if cfg!(feature = "eth") { "nucleo_h563zi_net" } else { "nucleo_h563zi" };
    pub const FW: &str = "fw-stm32h5";
    /// The LED's pin and the level that lights it, the green one; the button's and its level while pressed, the blue one
    pub const LED: Option<(u8, bool)> = Some((at(b'B', 0), true));
    pub const BUTTON: Option<(u8, bool)> = Some((at(b'C', 13), true));
    /// The UART's pins, as the board wires them to its ST-LINK, and their function
    pub const UART: (u8, u8, u8) = (at(b'D', 8), at(b'D', 9), 7);
    pub use super::{pac::USART3 as UART_PAC, peripherals::USART3 as UartPart};
    /// Not for programs: the LED, the UART and the debug port
    #[cfg(not(feature = "eth"))]
    pub const TAKEN: &[u8] = &[at(b'B', 0), UART.0, UART.1, at(b'A', 13), at(b'A', 14)];
    /// and the Ethernet's
    #[cfg(feature = "eth")]
    #[rustfmt::skip]
    pub const TAKEN: &[u8] = &[at(b'B', 0), UART.0, UART.1, at(b'A', 13), at(b'A', 14),
        at(b'A', 1), at(b'A', 2), at(b'A', 7), at(b'C', 1), at(b'C', 4), at(b'C', 5), at(b'B', 15), at(b'G', 11), at(b'G', 13)];
    pub const PORTS: &[u8] = b"ABCDEFGH";
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PB8";
    pub const ANALOG_PINS: &str = if cfg!(feature = "eth") { "PA0, PA3 to PA6, PB1, PC0, PC2, PC3" } else { "PA0 to PA7, PB1, PC0 to PC5" };
    analog!(ADC1: PA0 PA1 PA2 PA3 PA4 PA5 PA6 PA7 PB1 PC0 PC1 PC2 PC3 PC4 PC5);
    /// 250 MHz from a PLL on the chip's own oscillator
    pub fn clocks(config: &mut Config) {
        use rcc::*;
        config.rcc.hsi = Some(HSIPrescaler::DIV2);
        config.rcc.pll1 = Some(Pll {
            source: PllSource::HSI,
            prediv: PllPreDiv::DIV8,
            mul: PllMul::MUL125,
            divp: Some(PllDiv::DIV2),
            divq: Some(PllDiv::DIV5),
            divr: None,
        });
        config.rcc.sys = Sysclk::PLL1_P;
        config.rcc.voltage_scale = VoltageScale::Scale0;
    }
}

#[cfg(feature = "nucleo_wba55cg")]
mod board {
    use super::{at, rcc, Config};
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = "nucleo_wba55cg";
    pub const FW: &str = "fw-stm32wba";
    /// The LED's pin and the level that lights it, the blue one; the button's and its level while pressed, B1
    pub const LED: Option<(u8, bool)> = Some((at(b'B', 4), false));
    pub const BUTTON: Option<(u8, bool)> = Some((at(b'C', 13), false));
    /// The UART's pins, as the board wires them to its ST-LINK, and their function
    pub const UART: (u8, u8, u8) = (at(b'B', 12), at(b'A', 8), 7);
    pub use super::{pac::USART1 as UART_PAC, peripherals::USART1 as UartPart};
    /// Not for programs: the LED, the UART and the debug port
    pub const TAKEN: &[u8] = &[at(b'B', 4), UART.0, UART.1, at(b'A', 13), at(b'A', 14)];
    pub const PORTS: &[u8] = b"ABCH";
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "PA15";
    pub const ANALOG_PINS: &str = "PA0 to PA2, PA5 to PA7";
    analog!(ADC4: PA0 PA1 PA2 PA5 PA6 PA7);
    /// 48 MHz from a PLL on the chip's own oscillator: the most that its clock may rise by in one step, from 16 MHz, is
    /// 43. The radio's bus takes 32 at most, and its divider counts from the moment that the PLL is taken into use
    pub fn clocks(config: &mut Config) {
        use rcc::*;
        super::pac::RCC.cfgr4().modify(|w| w.set_hpre5(AHB5Prescaler::DIV2));
        config.rcc.pll1 = Some(Pll {
            source: PllSource::HSI,
            prediv: PllPreDiv::DIV1,
            mul: PllMul::MUL12,
            divp: None,
            divq: None,
            divr: Some(PllDiv::DIV4),
            frac: None,
        });
        config.rcc.sys = Sysclk::PLL1_R;
        config.rcc.ahb5_pre = AHB5Prescaler::DIV2;
        config.rcc.voltage_scale = VoltageScale::RANGE1;
        config.rcc.mux.adcsel = mux::Adcsel::HSI;
        config.rcc.mux.sai1sel = mux::Sai1sel::HSI; // embassy-stm32 stops at the start when this one's clock is not running
    }
}
use board::{BUTTON, FW, LED, PORTS, TAKEN};
pub use board::{ANALOG_PINS, A_PIN, BOARD};

/// A program that has not come round its main loop in this time is started again
const DOG_US: u32 = 8_000_000;

// ---- pins, by the chip's names for them: PA0, PB13

pub(crate) fn pin_number(name: &str) -> Option<u8> {
    let port = *name.strip_prefix('P')?.as_bytes().first()?;
    let n: u8 = name.get(2..)?.parse().ok()?;
    if n > 15 || !PORTS.contains(&port) {
        return None;
    }
    let n = at(port, n);
    (!TAKEN.contains(&n)).then_some(n)
}

fn port(n: u8) -> (pac::gpio::Gpio, usize) {
    // SAFETY: the ports follow each other at the same distance on all of these chips, and the board has this one
    let port = unsafe { pac::gpio::Gpio::from_ptr((pac::GPIOA.as_ptr() as *mut u8).add((n as usize / 16) * 0x400) as _) };
    (port, n as usize % 16)
}

/// Gives a pin to a part of the chip, or to the program: its mode, and the part's number for it
fn function(n: u8, mode: pac::gpio::vals::Moder, part: u8) {
    let (port, bit) = port(n);
    critical_section::with(|_| {
        port.afr(bit / 8).modify(|w| w.set_afr(bit % 8, part));
        port.moder().modify(|w| w.set_moder(bit, mode));
    });
}

pub(crate) fn pin_is_output(n: u8) -> bool {
    let (port, bit) = port(n);
    port.moder().read().moder(bit) == pac::gpio::vals::Moder::OUTPUT
}
pub(crate) fn pin_mode(n: u8, out: bool, pull: crate::Pull) {
    use pac::gpio::vals::{Moder, Pupdr};
    let (port, bit) = port(n);
    critical_section::with(|_| {
        port.pupdr().modify(|w| {
            w.set_pupdr(
                bit,
                match pull {
                    crate::Pull::None => Pupdr::FLOATING,
                    crate::Pull::Up => Pupdr::PULL_UP,
                    crate::Pull::Down => Pupdr::PULL_DOWN,
                },
            )
        });
        port.moder().modify(|w| w.set_moder(bit, if out { Moder::OUTPUT } else { Moder::INPUT }));
    });
}
pub(crate) fn pin_write(n: u8, high: bool) {
    let (port, bit) = port(n);
    port.bsrr().write(|w| if high { w.set_bs(bit, true) } else { w.set_br(bit, true) });
}
pub(crate) fn pin_read(n: u8) -> bool {
    let (port, bit) = port(n);
    port.idr().read().idr(bit) == pac::gpio::vals::Idr::HIGH
}

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED. Some of these have none that craft knows of: then only [`led_state`] tells.
pub fn led(on: bool) {
    if let Some((n, lit)) = LED {
        pin_write(n, on == lit);
    }
    LED_ON.store(on, Relaxed);
}
pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}

/// The board's button: true while pressed. False on a board that has none.
pub fn button() -> bool {
    BUTTON.is_some_and(|(n, pressed)| pin_read(n) == pressed)
}

// ---- voltages: against the supply, which is measured each time by the chip's own reference

/// The factory's readings, 12 bits: of the reference, and of the temperature sensor at two temperatures in degrees; and the
/// supply they were made at, in millivolts
struct Factory {
    reference: u32,
    cold: (u32, i32),
    hot: (u32, i32),
    supply: u32,
}

fn factory() -> Factory {
    // SAFETY: the addresses are the chip's datasheet's, beside its flash
    #[cfg(not(feature = "nucleo_wba55cg"))]
    let word = |at: usize| unsafe { (at as *const u16).read_volatile() as u32 };
    #[cfg(any(feature = "stm32f042", feature = "stm32f072"))]
    return Factory { reference: word(0x1fff_f7ba), cold: (word(0x1fff_f7b8), 30), hot: (word(0x1fff_f7c2), 110), supply: 3300 };
    #[cfg(any(feature = "stm32l432", feature = "nucleo_g071rb"))]
    return Factory { reference: word(0x1fff_75aa), cold: (word(0x1fff_75a8), 30), hot: (word(0x1fff_75ca), 130), supply: 3000 };
    #[cfg(feature = "nucleo_h563zi")]
    return Factory { reference: word(0x08ff_f810), cold: (word(0x08ff_f814), 30), hot: (word(0x08ff_f818), 130), supply: 3300 };
    #[cfg(feature = "nucleo_wba55cg")]
    return {
        let c = embassy_stm32::adc::adc4::Calibration::read();
        Factory { reference: c.vrefint_cal as u32, cold: (c.ts_cal1 as u32, 30), hot: (c.ts_cal2 as u32, 130), supply: 3000 }
    };
}

enum Input {
    Pin(AnyAdcChannel<'static, board::Converter>),
    Temperature,
}

/// The sum of eight readings of an input, and of the reference beside them, 12 bits each
#[cfg(not(any(feature = "stm32f042", feature = "stm32f072")))]
fn sums(input: Input) -> (u32, u32) {
    use embassy_stm32::adc::SampleTime;
    // SAFETY: the converter is this function's only, taken and let go here
    let part = unsafe { board::Converter::steal() };
    #[cfg(not(feature = "nucleo_wba55cg"))]
    let (mut adc, slow) = (Adc::new(part), {
        #[cfg(feature = "nucleo_g071rb")]
        let slow = SampleTime::CYCLES160_5;
        #[cfg(not(feature = "nucleo_g071rb"))]
        let slow = SampleTime::CYCLES640_5;
        slow
    });
    #[cfg(feature = "nucleo_wba55cg")]
    let (mut adc, slow) = (Adc::new_adc4(part), SampleTime::CYCLES814_5);
    #[cfg(not(feature = "nucleo_wba55cg"))]
    let mut reference = adc.enable_vrefint();
    #[cfg(feature = "nucleo_wba55cg")]
    let mut reference = adc.enable_vrefint_adc4();
    let mut read = |adc: &mut Adc<'_, board::Converter>, input: &mut dyn FnMut(&mut Adc<'_, board::Converter>) -> u16| {
        let (mut value, mut beside) = (0, 0);
        for _ in 0..8 {
            value += input(adc) as u32;
            beside += adc.blocking_read(&mut reference, slow) as u32;
        }
        (value, beside)
    };
    match input {
        Input::Pin(mut pin) => read(&mut adc, &mut |adc| adc.blocking_read(&mut pin, slow)),
        Input::Temperature => {
            #[cfg(not(feature = "nucleo_wba55cg"))]
            let mut sensor = adc.enable_temperature();
            #[cfg(feature = "nucleo_wba55cg")]
            let mut sensor = adc.enable_temperature_adc4();
            embassy_time::block_for(embassy_time::Duration::from_micros(120)); // it wakes up
            read(&mut adc, &mut |adc| adc.blocking_read(&mut sensor, slow))
        }
    }
}

/// As above: embassy-stm32 has only a waiting one for the STM32F0
#[cfg(any(feature = "stm32f042", feature = "stm32f072"))]
fn sums(input: Input) -> (u32, u32) {
    use embassy_stm32::adc::SampleTime;
    use pac::ADC1 as adc;
    rcc::enable_and_reset::<peripherals::ADC1>();
    adc.cfgr2().modify(|w| w.set_ckmode(pac::adc::vals::Ckmode::PCLK_DIV4)); // 12 MHz
    adc.cr().modify(|w| w.set_adcal(true));
    while adc.cr().read().adcal() {}
    cortex_m::asm::delay(100);
    adc.cr().modify(|w| w.set_aden(true));
    while !adc.isr().read().adrdy() {}
    adc.smpr().write(|w| w.set_smp(SampleTime::CYCLES239_5.into()));
    adc.ccr().modify(|w| {
        w.set_vrefen(true);
        w.set_tsen(true);
    });
    cortex_m::asm::delay(48 * 20); // both wake up
    let read = |channel: u8| {
        adc.chselr().write(|w| w.set_chsel_x(channel as usize, true));
        adc.cr().modify(|w| w.set_adstart(true));
        while !adc.isr().read().eoc() {}
        adc.dr().read().data() as u32 // which takes the flag down
    };
    let channel = match &input {
        Input::Pin(pin) => pin.get_hw_channel(),
        Input::Temperature => 16,
    };
    let (mut value, mut beside) = (0, 0);
    for _ in 0..8 {
        value += read(channel);
        beside += read(17);
    }
    rcc::disable::<peripherals::ADC1>();
    (value, beside)
}

/// The chip's own temperature, in tenths of a degree Celsius.
pub fn temperature() -> i32 {
    let f = factory();
    let (value, beside) = sums(Input::Temperature);
    if beside == 0 || f.hot.0 == f.cold.0 {
        return 0;
    }
    // what the reading would be at the supply that the factory's were made at
    let value = (value as u64 * f.reference as u64 / beside as u64) as i32;
    f.cold.1 * 10 + (value - f.cold.0 as i32) * (f.hot.1 - f.cold.1) * 10 / (f.hot.0 as i32 - f.cold.0 as i32)
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name)?;
    let pin = board::analog(name)?;
    let f = factory();
    function(n, pac::gpio::vals::Moder::ANALOG, 0);
    let (value, beside) = sums(Input::Pin(pin));
    pin_mode(n, false, crate::Pull::None);
    (beside > 0).then(|| (value as u64 * f.supply as u64 * f.reference as u64 / (beside as u64 * 4095)) as u32)
}

/// The chip starts again; a computer sees the port go before it comes back.
fn restart() -> ! {
    #[cfg(feature = "usb")]
    {
        pac::USB.bcdr().modify(|w| w.set_dppu(false));
        cortex_m::asm::delay(4_000_000); // 50 ms and more
    }
    cortex_m::peripheral::SCB::sys_reset();
}

// ---- the ROM's own bootloader, USB DFU

#[cfg(feature = "usb")]
mod loader {
    use super::restart;
    use core::mem::MaybeUninit;

    /// Kept over a restart: what the next start is to do, and how many starts in a row did not last ten seconds
    #[link_section = ".uninit.craft_next"]
    static mut NEXT: MaybeUninit<[u32; 2]> = MaybeUninit::uninit();
    const ROM: u32 = 0xdf0d_1f00;
    const RUN: u32 = 0xdf0d_1f01;
    #[cfg(not(feature = "stm32f042"))]
    const TRIES: u32 = 3;

    fn get() -> [u32; 2] {
        // SAFETY: any bits are a number, and nothing else has it
        unsafe { (&raw const NEXT as *const [u32; 2]).read_volatile() }
    }
    fn put(v: [u32; 2]) {
        // SAFETY: as above
        unsafe { (&raw mut NEXT as *mut [u32; 2]).write_volatile(v) }
    }
    /// Before anything else: into the ROM if that was asked for, or if the program does not get going.
    pub fn start() {
        #[cfg(not(feature = "stm32f042"))]
        {
            let [what, n] = get();
            let n = if what == RUN { n } else { 0 };
            if what == ROM || n >= TRIES {
                put([RUN, 0]);
                rom();
            }
            put([RUN, n + 1]);
        }
        #[cfg(feature = "stm32f042")]
        let _ = (get, put, ROM, RUN);
    }
    pub fn forget() {
        put([RUN, 0]);
    }
    /// The ROM as it expects to be: at address 0, with its own stack.
    #[cfg(not(feature = "stm32f042"))]
    fn rom() -> ! {
        use super::pac;
        const ROM_AT: *const u32 = if cfg!(feature = "stm32f072") { 0x1fff_c800 } else { 0x1fff_0000 } as _;
        pac::RCC.apb2enr().modify(|w| w.set_syscfgen(true));
        let _ = pac::RCC.apb2enr().read();
        #[cfg(feature = "stm32f072")]
        pac::SYSCFG.cfgr1().modify(|w| w.set_mem_mode(pac::syscfg::vals::MemMode::SYSTEM_FLASH));
        #[cfg(feature = "stm32l432")]
        pac::SYSCFG.memrmp().modify(|w| w.set_mem_mode(1)); // system memory
        cortex_m::asm::dsb();
        cortex_m::asm::isb();
        // SAFETY: its vector table; nothing of this program is needed again
        unsafe { cortex_m::asm::bootstrap(ROM_AT.read_volatile() as _, ROM_AT.add(1).read_volatile() as _) }
    }
    #[cfg(not(feature = "stm32f042"))]
    pub fn enter() -> ! {
        put([ROM, 0]);
        restart()
    }
    /// An STM32F042's ROM starts its bootloader by itself when the flash is empty: the program's first page goes, and the
    /// next one that is written brings it back.
    #[cfg(feature = "stm32f042")]
    pub fn enter() -> ! {
        super::pac::USB.bcdr().modify(|w| w.set_dppu(false)); // the serial port goes before the ROM's device comes
        cortex_m::asm::delay(4_800_000);
        cortex_m::interrupt::disable();
        let _ = restart as fn() -> !;
        // SAFETY: nothing runs after it
        unsafe { erase() }
    }
    /// In RAM, as what it erases may be where it is itself.
    #[cfg(feature = "stm32f042")]
    #[inline(never)]
    #[link_section = ".data.ram_func"]
    unsafe fn erase() -> ! {
        const FLASH: *mut u32 = 0x4002_2000 as _; // ACR, KEYR, OPTKEYR, SR, CR, AR
        FLASH.add(1).write_volatile(0x4567_0123);
        FLASH.add(1).write_volatile(0xcdef_89ab);
        while FLASH.add(3).read_volatile() & 1 != 0 {}
        FLASH.add(4).write_volatile(1 << 1); // a page
        FLASH.add(5).write_volatile(0x0800_0000);
        FLASH.add(4).write_volatile(1 << 1 | 1 << 6);
        while FLASH.add(3).read_volatile() & 1 != 0 {}
        FLASH.add(4).write_volatile(0);
        FLASH.add(2).write_volatile(0x4567_0123);
        FLASH.add(2).write_volatile(0xcdef_89ab);
        FLASH.add(4).write_volatile(1 << 9 | 1 << 13); // the option bytes read again, which is a restart
        loop {}
    }
}

/// Into the ROM's bootloader, which takes the next program over USB (DFU).
#[cfg(feature = "usb")]
pub fn dfu() -> ! {
    loader::enter()
}

struct Board {
    dog: IndependentWatchdog<'static, peripherals::IWDG>,
    uid: [u8; 12],
    /// Asked for by `++dfu`: done once the answer has gone out
    loader: bool,
    /// The board's name on the network
    #[cfg(feature = "eth")]
    host: craftcore::Str<32>,
}

impl Platform for Board {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..12].copy_from_slice(&self.uid);
        12
    }
    fn reboot(&mut self) {
        #[cfg(feature = "usb")]
        loader::forget();
        restart();
    }
    fn led(&mut self, on: bool) {
        led(on);
    }
    fn led_state(&self) -> bool {
        led_state()
    }
    fn ms(&self) -> Option<u32> {
        Some(crate::ms())
    }
    #[cfg(feature = "usb")]
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if craftcore::is_cmd(line, "dfu").is_none() {
            return false;
        }
        reply.text("ok, the DFU device (STM32 BOOTLOADER) comes up in a moment\n");
        self.loader = true;
        true
    }
    #[cfg(feature = "eth")]
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if craftcore::is_cmd(line, "net").is_none() {
            return false;
        }
        crate::eth::status(reply, self.host.as_str());
        true
    }
    #[cfg(feature = "eth")]
    fn help(&self) -> &str {
        "++net (the network's state)  "
    }
    #[cfg(feature = "usb")]
    fn help(&self) -> &str {
        "++dfu (to the chip's own bootloader)  "
    }
    async fn fw(&mut self, _args: Option<&str>, reply: &mut Reply<'_>) {
        reply.text(FW);
        #[cfg(feature = "usb")]
        reply.text(": no update bootloader on this board: ++dfu, then install the .bin over DFU\n");
        #[cfg(not(feature = "usb"))]
        reply.text(": no update bootloader on this board: a program goes in through the debug port\n");
    }
}

impl Chip for Board {
    fn feed(&mut self) {
        self.dog.pet();
    }
    #[cfg(feature = "usb")]
    fn going(&mut self) {
        loader::forget();
    }
    fn loader_asked(&self) -> bool {
        self.loader
    }
    #[cfg(feature = "usb")]
    fn loader(&mut self) {
        loader::enter();
    }
}

/// What [`main!`](crate::main) starts.
#[doc(hidden)]
pub fn start<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) -> ! {
    #[cfg(feature = "usb")]
    loader::start();
    block_on(run(name, version, device, app));
    unreachable!()
}

async fn run<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) {
    let mut config = Config::default();
    board::clocks(&mut config);
    let p = embassy_stm32::init(config);
    let mut dog = IndependentWatchdog::new(p.IWDG, DOG_US);
    dog.unleash();
    led(false);
    if let Some((n, _)) = LED {
        pin_mode(n, true, crate::Pull::None);
    }
    if let Some((n, pressed)) = BUTTON {
        pin_mode(n, false, if pressed { crate::Pull::Down } else { crate::Pull::Up });
    }

    let info = Info { name, title: name, what: name, fw: FW, version: version_text(version) };
    let board = Board {
        dog,
        uid: embassy_stm32::uid::uid(),
        loader: false,
        #[cfg(feature = "eth")]
        host: craftcore::Str::new(),
    };
    let mut craft = Craft::new(info, board, device);
    #[cfg(feature = "usb")]
    {
        /// ST's own ids for a USB serial port
        const IDS: (u16, u16) = (0x0483, 0x5740);
        let driver = embassy_stm32::usb::Driver::new(p.USB, Irqs, p.PA12, p.PA11);
        crate::usb::run(driver, IDS, name, &mut craft, app).await;
    }
    #[cfg(feature = "uart")]
    {
        uart_start();
        #[cfg(feature = "eth")]
        let (host, id) = {
            use core::fmt::Write as _;
            let (mut host, mut id) = (craftcore::Str::<32>::new(), craftcore::Str::<96>::new());
            let _ = host.write_str(craft.name());
            let _ = craft.id_line(&mut id);
            craft.platform.host = host;
            (host, id)
        };
        #[cfg(feature = "eth")]
        let app = {
            let parts = crate::eth::Parts {
                eth: p.ETH,
                station: p.ETH_SMA,
                random: p.RNG,
                clock: p.PA1,
                mdio: p.PA2,
                mdc: p.PC1,
                carrier: p.PA7,
                received: (p.PC4, p.PC5),
                sent: (p.PG13, p.PB15),
                sending: p.PG11,
            };
            embassy_futures::join::join(app, crate::eth::run(parts, embassy_stm32::uid::uid(), host.as_str(), id.as_str()))
        };
        crate::uart::run(&mut craft, app).await;
    }
}

#[cfg(feature = "usb")]
embassy_stm32::bind_interrupts!(struct Irqs {
    USB => embassy_stm32::usb::InterruptHandler<peripherals::USB>;
});

// ---- the UART, a byte at a time

#[cfg(feature = "uart")]
use board::{UartPart, UART, UART_PAC};

#[cfg(feature = "uart")]
fn uart_start() {
    use pac::gpio::vals::Moder;
    rcc::enable_and_reset::<UartPart>();
    pin_mode(UART.1, false, crate::Pull::Up);
    function(UART.0, Moder::ALTERNATE, UART.2);
    function(UART.1, Moder::ALTERNATE, UART.2);
    let hz = rcc::frequency::<UartPart>().0;
    UART_PAC.brr().write_value(pac::usart::regs::Brr((hz + 115_200 / 2) / 115_200));
    UART_PAC.cr1().write(|w| {
        w.set_te(true);
        w.set_re(true);
        w.set_rxneie(true);
        w.set_ue(true);
    });
    // SAFETY: its handler is below, and shares nothing but the ring
    unsafe {
        #[cfg(feature = "nucleo_g071rb")]
        cortex_m::peripheral::NVIC::unmask(pac::Interrupt::USART2);
        #[cfg(feature = "nucleo_h563zi")]
        cortex_m::peripheral::NVIC::unmask(pac::Interrupt::USART3);
        #[cfg(feature = "nucleo_wba55cg")]
        cortex_m::peripheral::NVIC::unmask(pac::Interrupt::USART1);
    }
}

#[cfg(feature = "uart")]
pub(crate) fn uart_ready() -> bool {
    UART_PAC.isr().read().txe()
}
#[cfg(feature = "uart")]
pub(crate) fn uart_send(c: u8) {
    UART_PAC.tdr().write(|w| w.set_dr(c as u16));
}

#[cfg(feature = "uart")]
#[cfg_attr(feature = "nucleo_g071rb", export_name = "USART2")]
#[cfg_attr(feature = "nucleo_h563zi", export_name = "USART3")]
#[cfg_attr(feature = "nucleo_wba55cg", export_name = "USART1")]
extern "C" fn uart_interrupt() {
    while UART_PAC.isr().read().rxne() {
        crate::uart::RECEIVED.push(UART_PAC.rdr().read().dr() as u8);
    }
    // an overrun or a framing error: cleared, and on
    UART_PAC.icr().write(|w| {
        w.set_ore(true);
        w.set_fe(true);
        w.set_ne(true);
        w.set_pe(true);
    });
}

/// The program has panicked, or run into a fault.
pub(crate) fn crashed() -> ! {
    // counted as every start is; after the third in a row one with a bootloader waits in it
    restart()
}
