// SPDX-License-Identifier: Apache-2.0
//! The boards with an nRF52: Seeed's XIAO nRF52840, whose program lives behind Adafruit's UF2 bootloader, and Nordic's nRF52
//! DK (nRF52832), whose line protocol goes on a UART to its J-Link's serial port.
use core::future::Future;
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};

use craftcore::{Craft, Device, Info, Platform, Reply};
use embassy_nrf::config::{Config, Debug, HfclkSource, LfclkSource};
use embassy_nrf::gpio::{AnyPin, Flex, OutputDrive};
use embassy_nrf::pac;

use crate::link::{block_on, version_text, Chip};

const FW: &str = "fw-nrf52";

#[cfg(feature = "xiao_nrf52840")]
mod board {
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = "xiao_nrf52840";
    /// The LED's pin, and the level that lights it: the red one of three
    pub const LED: (u8, bool) = (26, false);
    /// Not for programs: the 32 kHz crystal, the reset pin and the LED
    pub const TAKEN: &[u8] = &[0, 1, 18, LED.0];
    pub const PINS: u8 = 48;
    /// Its button is the reset pin's
    pub const BUTTON: Option<u8> = None;
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "P1.11";
    pub const ANALOG_PINS: &str = "P0.02 to P0.05, P0.28 to P0.31";
}
#[cfg(feature = "nrf52dk")]
mod board {
    /// The board's id, as the console and the IDE have it.
    pub const BOARD: &str = "nrf52dk";
    /// The LED's pin, and the level that lights it: LED1
    pub const LED: (u8, bool) = (17, false);
    /// The UART's pins, as the board wires them to its J-Link
    pub const TX: u8 = 6;
    pub const RX: u8 = 8;
    /// Not for programs: the 32 kHz crystal, the UART, the reset pin and the LED
    pub const TAKEN: &[u8] = &[0, 1, TX, RX, 21, LED.0];
    pub const PINS: u8 = 32;
    /// Button 1, low while pressed
    pub const BUTTON: Option<u8> = Some(13);
    /// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
    pub const A_PIN: &str = "P0.11";
    pub const ANALOG_PINS: &str = "P0.02 to P0.05, P0.28 to P0.31";
}
use board::{BUTTON, LED, PINS, TAKEN};
pub use board::{ANALOG_PINS, A_PIN, BOARD};

// ---- pins, by the chip's names for them: P0.13, P1.02

pub(crate) fn pin_number(name: &str) -> Option<u8> {
    let (port, n) = name.strip_prefix('P')?.split_once('.')?;
    let (port, n): (u8, u8) = (port.parse().ok()?, n.parse().ok()?);
    if port > 1 || n > 31 {
        return None;
    }
    let n = port * 32 + n;
    (n < PINS && !TAKEN.contains(&n)).then_some(n)
}

fn port(n: u8) -> (pac::gpio::Gpio, usize) {
    #[cfg(feature = "xiao_nrf52840")]
    if n >= 32 {
        return (pac::P1, n as usize - 32);
    }
    (pac::P0, n as usize)
}

pub(crate) fn pin_is_output(n: u8) -> bool {
    let (port, bit) = port(n);
    port.dir().read().pin(bit) == pac::gpio::vals::Dir::Output
}
pub(crate) fn pin_mode(n: u8, out: bool, pull: crate::Pull) {
    // SAFETY: the pin is not the board's own; two takers of the same one is the program's own business
    let mut pin = Flex::new(unsafe { AnyPin::steal(n) });
    let pull = match pull {
        crate::Pull::None => embassy_nrf::gpio::Pull::None,
        crate::Pull::Up => embassy_nrf::gpio::Pull::Up,
        crate::Pull::Down => embassy_nrf::gpio::Pull::Down,
    };
    if out {
        pin.set_as_input_output(pull, OutputDrive::Standard);
    } else {
        pin.set_as_input(pull);
    }
    core::mem::forget(pin); // it stays so
}
pub(crate) fn pin_write(n: u8, high: bool) {
    let (port, bit) = port(n);
    if high {
        port.outset().write(|w| w.set_pin(bit, true));
    } else {
        port.outclr().write(|w| w.set_pin(bit, true));
    }
}
pub(crate) fn pin_read(n: u8) -> bool {
    let (port, bit) = port(n);
    port.in_().read().pin(bit)
}

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED.
pub fn led(on: bool) {
    pin_write(LED.0, on == LED.1);
    LED_ON.store(on, Relaxed);
}
pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}

/// The board's button: true while pressed. False on a board that has none for programs (a XIAO).
pub fn button() -> bool {
    BUTTON.is_some_and(|n| !pin_read(n))
}

/// The chip's own temperature, in tenths of a degree Celsius.
pub fn temperature() -> i32 {
    let temp = pac::TEMP;
    temp.events_datardy().write_value(0);
    temp.tasks_start().write_value(1);
    while temp.events_datardy().read() == 0 {}
    let quarters = temp.temp().read() as i32;
    temp.tasks_stop().write_value(1);
    quarters * 10 / 4
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    use pac::saadc::vals::{Gain, Psel, Refsel, Tacq, Val};
    let n = pin_number(name)?;
    let input = [2, 3, 4, 5, 28, 29, 30, 31].iter().position(|&a| a == n)?;
    let (adc, mut value, mut sum) = (pac::SAADC, 0i16, 0i32);
    adc.resolution().write(|w| w.set_val(Val::_12bit));
    adc.oversample().write(|_| {});
    adc.samplerate().write(|_| {});
    adc.ch(0).pseln().write(|_| {});
    adc.ch(0).pselp().write(|w| w.set_pselp(Psel::from_bits(input as u8 + 1)));
    adc.ch(0).config().write(|w| {
        w.set_gain(Gain::Gain16); // of the chip's own 0.6 V, against ground: 3.6 V in all
        w.set_refsel(Refsel::Internal);
        w.set_tacq(Tacq::_40us);
    });
    adc.result().ptr().write_value(&raw mut value as u32);
    adc.result().maxcnt().write(|w| w.set_maxcnt(1));
    adc.enable().write(|w| w.set_enable(true));
    for _ in 0..8 {
        adc.events_started().write_value(0);
        adc.tasks_start().write_value(1);
        while adc.events_started().read() == 0 {}
        adc.events_end().write_value(0);
        adc.tasks_sample().write_value(1);
        while adc.events_end().read() == 0 {}
        // SAFETY: the converter has written it, by the address it was given
        sum += unsafe { (&raw const value).read_volatile() } as i32;
    }
    adc.events_stopped().write_value(0);
    adc.tasks_stop().write_value(1);
    while adc.events_stopped().read() == 0 {}
    adc.enable().write(|w| w.set_enable(false));
    adc.ch(0).pselp().write(|_| {});
    Some((sum.max(0) * 3600 / 4096 / 8) as u32)
}

// ---- the watchdog, on the 32 kHz clock: only a restart stops it, and one that runs from before keeps its settings

fn watchdog_start() {
    let dog = pac::WDT;
    if !dog.runstatus().read().runstatus() {
        dog.config().write(|w| {
            w.set_sleep(pac::wdt::vals::Sleep::Run);
            w.set_halt(pac::wdt::vals::Halt::Pause);
        });
        dog.crv().write_value(8 * 32768); // 8 s
        dog.rren().write(|w| w.set_rr(0, true));
        dog.tasks_start().write_value(1);
    }
    watchdog_feed();
}
fn watchdog_feed() {
    pac::WDT.rr(0).write(|w| w.set_rr(pac::wdt::vals::Rr::Reload));
}

/// The chip starts again; a computer sees the port go before it comes back.
fn restart() -> ! {
    #[cfg(feature = "usb")]
    pac::USBD.usbpullup().write(|_| {});
    cortex_m::asm::delay(64_000 * 50);
    cortex_m::peripheral::SCB::sys_reset();
}

// ---- Adafruit's bootloader

#[cfg(feature = "xiao_nrf52840")]
mod loader {
    use super::{pac, restart};
    // what it reads at its start from a register that a restart keeps
    const STAY: u8 = 0x57; // with its drive and its serial port
    const SKIP: u8 = 0x6d; // straight to the program
    /// This many starts in a row that did not last ten seconds, and the next one is the bootloader's
    const TRIES: u8 = 3;

    fn next(what: u8) {
        pac::POWER.gpregret().write(|w| w.set_gpregret(what));
    }
    /// Counts the starts in the chip's other such register.
    pub fn count() {
        let n = pac::POWER.gpregret2().read().gpregret();
        if n >= TRIES {
            super::uf2();
        }
        pac::POWER.gpregret2().write(|w| w.set_gpregret(n + 1));
    }
    pub fn forget() {
        pac::POWER.gpregret2().write(|_| {});
    }
    pub fn skip() -> ! {
        forget();
        next(SKIP);
        restart()
    }
    pub fn stay() -> ! {
        forget();
        next(STAY);
        restart()
    }
}

/// Into the board's bootloader, which has a USB drive for the next program.
#[cfg(feature = "xiao_nrf52840")]
pub fn uf2() -> ! {
    loader::stay()
}

#[derive(Default)]
struct Board {
    /// Asked for by `++uf2`: done once the answer has gone out
    loader: bool,
}

impl Platform for Board {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        // as the C craftcore gives it, so that a board is the same one whichever language its program is in
        let id = pac::FICR.deviceid(0).read() as u64 | (pac::FICR.deviceid(1).read() as u64) << 32;
        out[..8].copy_from_slice(&id.to_be_bytes());
        8
    }
    fn reboot(&mut self) {
        #[cfg(feature = "xiao_nrf52840")]
        loader::skip();
        #[cfg(not(feature = "xiao_nrf52840"))]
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
    #[cfg(feature = "xiao_nrf52840")]
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if craftcore::is_cmd(line, "uf2").is_none() {
            return false;
        }
        reply.text("ok, the board's drive comes up in a moment\n");
        self.loader = true;
        true
    }
    #[cfg(feature = "xiao_nrf52840")]
    fn help(&self) -> &str {
        "++uf2 (to the board's own bootloader and its USB drive)  "
    }
    async fn fw(&mut self, _args: Option<&str>, reply: &mut Reply<'_>) {
        reply.text(FW);
        #[cfg(feature = "xiao_nrf52840")]
        reply.text(": no update bootloader of craftcore's on this board: ++uf2, then the .uf2 onto its drive\n");
        #[cfg(not(feature = "xiao_nrf52840"))]
        reply.text(": no update bootloader on this board: a program goes in through the debug port\n");
    }
}

impl Chip for Board {
    fn feed(&mut self) {
        watchdog_feed();
    }
    #[cfg(feature = "xiao_nrf52840")]
    fn going(&mut self) {
        loader::forget();
    }
    fn loader_asked(&self) -> bool {
        self.loader
    }
    #[cfg(feature = "xiao_nrf52840")]
    fn loader(&mut self) {
        loader::stay();
    }
}

/// What [`main!`](crate::main) starts.
#[doc(hidden)]
pub fn start<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) -> ! {
    block_on(run(name, version, device, app));
    unreachable!()
}

async fn run<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) {
    let mut config = Config::default();
    config.hfclk_source = HfclkSource::ExternalXtal; // USB and a UART's baud rate are only as good as their clock
    config.lfclk_source = LfclkSource::ExternalXtal;
    if cfg!(feature = "xiao_nrf52840") {
        config.debug = Debug::NotConfigured; // as the bootloader left it
    }
    watchdog_start();
    #[cfg(feature = "xiao_nrf52840")]
    loader::count();
    let _p = embassy_nrf::init(config);
    led(false);
    pin_mode(LED.0, true, crate::Pull::None);
    if let Some(n) = BUTTON {
        pin_mode(n, false, crate::Pull::Up);
    }

    let info = Info { name, title: name, what: name, fw: FW, version: version_text(version) };
    let mut craft = Craft::new(info, Board::default(), device);
    #[cfg(feature = "usb")]
    {
        use embassy_nrf::usb::vbus_detect::HardwareVbusDetect;
        /// The ids Nordic's own examples give a USB serial port
        const IDS: (u16, u16) = (0x1915, 0x520f);
        let driver = embassy_nrf::usb::Driver::new(_p.USBD, Irqs, HardwareVbusDetect::new(Irqs));
        crate::usb::run(driver, IDS, name, &mut craft, app).await;
    }
    #[cfg(feature = "uart")]
    {
        uart_start();
        crate::uart::run(&mut craft, app).await;
    }
}

#[cfg(feature = "usb")]
embassy_nrf::bind_interrupts!(struct Irqs {
    USBD => embassy_nrf::usb::InterruptHandler<embassy_nrf::peripherals::USBD>;
    CLOCK_POWER => embassy_nrf::usb::vbus_detect::InterruptHandler;
});

// ---- the UART: the chip's older one, a byte at a time

#[cfg(feature = "uart")]
fn uart() -> pac::uart::Uart {
    pac::UART0
}

#[cfg(feature = "uart")]
fn uart_start() {
    use board::{RX, TX};
    pin_write(TX, true); // idle high before the pin is the UART's
    pin_mode(TX, true, crate::Pull::None);
    pin_mode(RX, false, crate::Pull::Up);
    let uart = uart();
    uart.pseltxd().write_value(pac::shared::regs::Psel(TX as u32));
    uart.pselrxd().write_value(pac::shared::regs::Psel(RX as u32));
    uart.config().write(|_| {});
    uart.baudrate().write(|w| w.set_baudrate(pac::uart::vals::Baudrate::Baud115200));
    uart.enable().write(|w| w.set_enable(pac::uart::vals::Enable::Enabled));
    uart.intenset().write(|w| {
        w.set_rxdrdy(true);
        w.set_error(true);
    });
    // SAFETY: its handler is below, and shares nothing but the ring
    unsafe { cortex_m::peripheral::NVIC::unmask(pac::Interrupt::UARTE0) };
    uart.tasks_startrx().write_value(1);
    uart.tasks_starttx().write_value(1);
}

/// Has a byte been given to it since it was started? It says that one is out only after a first one
#[cfg(feature = "uart")]
static SENT: AtomicBool = AtomicBool::new(false);
#[cfg(feature = "uart")]
pub(crate) fn uart_ready() -> bool {
    !SENT.load(Relaxed) || uart().events_txdrdy().read() != 0
}
#[cfg(feature = "uart")]
pub(crate) fn uart_send(c: u8) {
    SENT.store(true, Relaxed);
    uart().events_txdrdy().write_value(0);
    uart().txd().write(|w| w.set_txd(c));
}

#[cfg(feature = "uart")]
#[no_mangle]
extern "C" fn UARTE0() {
    let uart = uart();
    while uart.events_rxdrdy().read() != 0 {
        uart.events_rxdrdy().write_value(0);
        crate::uart::RECEIVED.push(uart.rxd().read().rxd());
    }
    if uart.events_error().read() != 0 {
        // a framing error or an overrun: cleared, and on
        uart.errorsrc().write_value(uart.errorsrc().read());
        uart.events_error().write_value(0);
    }
}

/// The program has panicked, or run into a fault.
pub(crate) fn crashed() -> ! {
    // counted as every start is; after the third in a row a XIAO waits in its bootloader
    restart()
}
