// SPDX-License-Identifier: Apache-2.0
//! The boards with one of Espressif's chips: an ESP32, an ESP32-S3, an ESP32-C3 or an ESP32-C6, on Espressif's own esp-hal.
//! The program lies in one of the two places that craftcore's C program for the same board has (fw-esp32/partitions.csv),
//! behind ESP-IDF's bootloader: a board changes from one language to the other with `++fw`.
use core::cell::RefCell;
use core::fmt::Write as _;
use core::future::{poll_fn, Future};
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};
use core::task::{Poll, Waker};

use craftcore::fw::{Fault, Slot, Slots, State, Update, BLOCK};
use craftcore::{Craft, Device, Info, Platform, Reply, Str};
use embassy_futures::join::join3;
use embedded_storage::nor_flash::{ErrorType, NorFlash, NorFlashError, NorFlashErrorKind, ReadNorFlash};
use esp_hal::analog::adc::{Adc, AdcConfig, Attenuation};
use esp_hal::flash::{self, Flash};
use esp_hal::gpio::{AnyPin, Flex, InputConfig, OutputConfig, Pull};
use esp_hal::peripherals;
use esp_hal::rtc_cntl::{Rtc, Rwdt, RwdtStage};
use esp_hal::Blocking;

use crate::link::{block_on, lines, version_text, Chip, Event, Link};

/// What the program's image says of itself, for ESP-IDF's bootloader and tools
mod description {
    esp_bootloader_esp_idf::esp_app_desc!();
}

#[cfg(feature = "feather_esp32s3")]
mod board {
    pub const BOARD: &str = "feather_esp32s3";
    pub const LED: Option<(u8, bool)> = Some((13, true));
    pub const BUTTON: u8 = 0;
    pub const PINS: u8 = 49;
    /// USB, the flash and its RAM
    pub const TAKEN: &[u8] = &[19, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32];
    pub const A_PIN: &str = "GPIO5";
    pub const ANALOG_PINS: &str = "GPIO1 to GPIO10";
}
#[cfg(feature = "maker_esp32")]
mod board {
    pub const BOARD: &str = "maker_esp32";
    pub const LED: Option<(u8, bool)> = Some((2, true));
    pub const BUTTON: u8 = 0;
    pub const PINS: u8 = 40;
    /// The serial port, the flash, and what the chip does not have
    pub const TAKEN: &[u8] = &[1, 3, 6, 7, 8, 9, 10, 11, 20, 24, 28, 29, 30, 31];
    pub const A_PIN: &str = "GPIO5";
    pub const ANALOG_PINS: &str = "GPIO32 to GPIO39";
}
#[cfg(feature = "xiao_esp32c3")]
mod board {
    pub const BOARD: &str = "xiao_esp32c3";
    pub const LED: Option<(u8, bool)> = None;
    pub const BUTTON: u8 = 9;
    pub const PINS: u8 = 22;
    /// The flash, and USB
    pub const TAKEN: &[u8] = &[12, 13, 14, 15, 16, 17, 18, 19];
    pub const A_PIN: &str = "GPIO5";
    pub const ANALOG_PINS: &str = "GPIO0 to GPIO4";
}
#[cfg(feature = "xiao_esp32c6")]
mod board {
    pub const BOARD: &str = "xiao_esp32c6";
    pub const LED: Option<(u8, bool)> = Some((15, false));
    pub const BUTTON: u8 = 9;
    pub const PINS: u8 = 31;
    /// USB, and the flash
    pub const TAKEN: &[u8] = &[12, 13, 24, 25, 26, 27, 28, 29, 30];
    pub const A_PIN: &str = "GPIO21";
    pub const ANALOG_PINS: &str = "GPIO0 to GPIO6";
}
pub use board::{ANALOG_PINS, A_PIN, BOARD};
use board::{BUTTON, LED, PINS, TAKEN};

const FW: &str = "fw-esp32";
/// The watchdog restarts a program that has not come round its main loop in this time
const DOG: esp_hal::time::Duration = esp_hal::time::Duration::from_secs(8);

// ---- time: the chip's own microseconds. The program never sleeps, and looks at all its timers again and again

struct Clock;
embassy_time_driver::time_driver_impl!(static CLOCK: Clock = Clock);
impl embassy_time_driver::Driver for Clock {
    fn now(&self) -> u64 {
        esp_hal::time::Instant::now().duration_since_epoch().as_micros()
    }
    fn schedule_wake(&self, _: u64, _: &Waker) {}
}

// ---- pins

/// "GPIO5", as in the datasheet, or "IO5", as on many boards
pub(crate) fn pin_number(name: &str) -> Option<u8> {
    let n: u8 = name.strip_prefix("GPIO").or_else(|| name.strip_prefix("IO"))?.parse().ok()?;
    (n < PINS && !TAKEN.contains(&n) && LED.is_none_or(|(led, _)| n != led)).then_some(n)
}

/// An ESP32's upper pins are inputs only, and have no pulls
fn drives(n: u8) -> bool {
    !cfg!(feature = "maker_esp32") || n < 34
}

fn with(n: u8, f: impl FnOnce(&mut Flex<'static>)) {
    // SAFETY: the pin is not the board's own; two takers of the same one is the program's own business
    let mut pin = Flex::new(unsafe { AnyPin::steal(n) });
    f(&mut pin);
    core::mem::forget(pin); // it stays so
}
fn pulls(pull: crate::Pull) -> Pull {
    match pull {
        crate::Pull::None => Pull::None,
        crate::Pull::Up => Pull::Up,
        crate::Pull::Down => Pull::Down,
    }
}

macro_rules! bank {
    ($n:expr, $low:ident, $high:ident, $r:ident => $do:expr) => {{
        let gpio = peripherals::GPIO::regs();
        #[cfg(any(feature = "feather_esp32s3", feature = "maker_esp32"))]
        if $n >= 32 {
            let $r = gpio.$high();
            $do
        } else {
            let $r = gpio.$low();
            $do
        }
        #[cfg(not(any(feature = "feather_esp32s3", feature = "maker_esp32")))]
        {
            let $r = gpio.$low();
            $do
        }
    }};
}
pub(crate) fn pin_is_output(n: u8) -> bool {
    bank!(n, enable, enable1, r => r.read().bits() & (1 << (n % 32)) != 0)
}
pub(crate) fn pin_mode(n: u8, out: bool, pull: crate::Pull) {
    with(n, |pin| {
        if out && drives(n) {
            pin.apply_output_config(&OutputConfig::default().with_pull(pulls(pull)));
            pin.set_output_enable(true);
        } else {
            pin.set_output_enable(false);
            pin.apply_input_config(&InputConfig::default().with_pull(if drives(n) { pulls(pull) } else { Pull::None }));
        }
        pin.set_input_enable(true); // what the wire is at is read back
    });
}
pub(crate) fn pin_write(n: u8, high: bool) {
    // SAFETY: one bit is one pin
    if high {
        bank!(n, out_w1ts, out1_w1ts, r => { r.write(|w| unsafe { w.bits(1 << (n % 32)) }); })
    } else {
        bank!(n, out_w1tc, out1_w1tc, r => { r.write(|w| unsafe { w.bits(1 << (n % 32)) }); })
    }
}
pub(crate) fn pin_read(n: u8) -> bool {
    bank!(n, in_, in1, r => r.read().bits() & (1 << (n % 32)) != 0)
}

// ---- the LED and the button

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED. A XIAO ESP32-C3 has none: then only [`led_state`] tells.
pub fn led(on: bool) {
    if let Some((n, lit)) = LED {
        pin_write(n, on == lit);
    }
    LED_ON.store(on, Relaxed);
}
pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}
/// The board's button, BOOT: true while pressed.
pub fn button() -> bool {
    !pin_read(BUTTON)
}

// ---- voltages and the temperature

#[cfg(feature = "maker_esp32")]
type Calibration = esp_hal::analog::adc::AdcCalLine<peripherals::ADC1<'static>>;
#[cfg(not(feature = "maker_esp32"))]
type Calibration = esp_hal::analog::adc::AdcCalCurve<peripherals::ADC1<'static>>;

macro_rules! analog {
    ($n:expr, $($number:literal $pin:ident)*) => {
        match $n {
            $($number => {
                let mut config = AdcConfig::new();
                // SAFETY: the converter is this function's only, taken and let go here; the pin is a free one
                let (adc, pin) = unsafe { (peripherals::ADC1::steal(), peripherals::$pin::steal()) };
                // by the factory's calibration of the chip
                let mut pin = config.enable_pin_with_cal::<_, Calibration>(pin, Attenuation::_11dB).ok()?;
                let mut adc = Adc::new(adc, config).ok()?;
                let mut sum = 0;
                for _ in 0..16 {
                    sum += loop {
                        match adc.read_oneshot(&mut pin) {
                            Ok(mv) => break mv as u32,
                            Err(nb::Error::WouldBlock) => {}
                            Err(_) => return None,
                        }
                    };
                }
                Some(sum / 16)
            })*
            _ => None,
        }
    };
}

/// The voltage of an analog pin ([`ANALOG_PINS`]), in millivolts, up to some 3100.
pub fn millivolts(name: &str) -> Option<u32> {
    let n = pin_number(name)?;
    let out = pin_is_output(n);
    #[cfg(feature = "feather_esp32s3")]
    let mv = analog!(n, 1 GPIO1 2 GPIO2 3 GPIO3 4 GPIO4 5 GPIO5 6 GPIO6 7 GPIO7 8 GPIO8 9 GPIO9 10 GPIO10);
    #[cfg(feature = "maker_esp32")]
    let mv = analog!(n, 32 GPIO32 33 GPIO33 34 GPIO34 35 GPIO35 36 GPIO36 37 GPIO37 38 GPIO38 39 GPIO39);
    #[cfg(feature = "xiao_esp32c3")]
    let mv = analog!(n, 0 GPIO0 1 GPIO1 2 GPIO2 3 GPIO3 4 GPIO4);
    #[cfg(feature = "xiao_esp32c6")]
    let mv = analog!(n, 0 GPIO0 1 GPIO1 2 GPIO2 3 GPIO3 4 GPIO4 5 GPIO5 6 GPIO6);
    pin_mode(n, out, crate::Pull::None); // it was given to the converter
    mv
}

/// The chip's own temperature, in tenths of a degree Celsius. An ESP32 has no sensor: 0.
pub fn temperature() -> i32 {
    #[cfg(not(feature = "maker_esp32"))]
    {
        use esp_hal::tsens::{Config, TemperatureSensor};
        // SAFETY: the sensor is this function's only, taken and let go here
        let Ok(mut sensor) = TemperatureSensor::new(unsafe { peripherals::TSENS::steal() }, Config::default()) else { return 0 };
        let t = sensor.get_temperature();
        (t.to_celsius().unwrap_or(t.to_uncalibrated_celsius()) * 10.0) as i32
    }
    #[cfg(feature = "maker_esp32")]
    0
}

// ---- the two places for a program, and ESP-IDF's notes of which one starts

const PLACES: [u32; 2] = [0x1_0000, 0x1d_0000];
const PLACE: u32 = 0x1c_0000;
const NOTES: u32 = 0xe000; // two sectors, a note in each: the valid one with the greater number counts
const SECTOR: u32 = 4096;

#[derive(Clone, Copy)]
struct Note {
    /// 1, 2, 3 …: odd ones start the first place, even ones the second
    number: u32,
    state: u32,
}
const NEW: u32 = 0;
const PENDING: u32 = 1; // the bootloader has started it once
const VALID: u32 = 2;
const INVALID: u32 = 3;
const ABORTED: u32 = 4; // and it was not confirmed before the next start

/// The check of a note, as ESP-IDF counts it: a CRC-32 of its number that starts from 0
fn check(number: u32) -> u32 {
    let mut c = number;
    for _ in 0..32 {
        c = (c >> 1) ^ (0xedb8_8320 & 0u32.wrapping_sub(c & 1));
    }
    !c
}

struct Places<'a> {
    flash: &'a RefCell<Flash<'static, Blocking>>,
    running: usize,
    feed: &'a dyn Fn(),
}

impl Places<'_> {
    fn note(&mut self, i: usize) -> Option<Note> {
        let mut w = [0u32; 8];
        self.flash.borrow_mut().read(NOTES + i as u32 * SECTOR, &mut w).ok()?;
        (w[0] != u32::MAX && w[7] == check(w[0])).then_some(Note { number: w[0], state: w[6] })
    }
    /// Which of the notes counts
    fn newest(&mut self) -> Option<(usize, Note)> {
        let usable = |n: &Note| n.state != INVALID && n.state != ABORTED;
        let (a, b) = (self.note(0).filter(usable), self.note(1).filter(usable));
        match (a, b) {
            (Some(a), Some(b)) if b.number > a.number => Some((1, b)),
            (Some(a), _) => Some((0, a)),
            (None, Some(b)) => Some((1, b)),
            (None, None) => None,
        }
    }
    fn put(&mut self, i: usize, note: Note) -> Result<(), Fault> {
        let mut w = [u32::MAX; 8];
        (w[0], w[6], w[7]) = (note.number, note.state, check(note.number));
        let at = NOTES + i as u32 * SECTOR;
        // SAFETY: nothing of the program is there
        unsafe {
            let mut flash = self.flash.borrow_mut();
            flash.erase(at, at + SECTOR).map_err(|_| Fault)?;
            flash.write(at, &w).map_err(|_| Fault)
        }
    }
}

impl Slots for Places<'_> {
    fn room(&self) -> u32 {
        PLACE - SECTOR
    }
    fn boot(&mut self) -> Str<16> {
        let mut s = Str::new();
        let _ = s.write_str("ESP-IDF");
        s
    }
    async fn state(&mut self) -> Result<State, Fault> {
        let newest = self.newest();
        if newest.is_some_and(|(_, n)| n.state == PENDING) {
            return Ok(State::Trial);
        }
        let back = (0..2).any(|i| self.note(i).is_some_and(|n| n.state == INVALID || n.state == ABORTED));
        Ok(if back { State::Reverted } else { State::Normal })
    }
    async fn read(&mut self, slot: Slot, offset: u32, buf: &mut [u8]) -> Result<(), Fault> {
        (self.feed)();
        let from = PLACES[if slot == Slot::A { self.running } else { 1 - self.running }];
        // by whole words, and never from the flash into anything but RAM
        let (mut words, mut at) = ([0u32; 64], offset & !3);
        let (mut skip, mut done) = ((offset & 3) as usize, 0);
        while done < buf.len() {
            let n = (buf.len() - done).min(256 - skip);
            let count = (skip + n).div_ceil(4);
            self.flash.borrow_mut().read(from + at, &mut words[..count]).map_err(|_| Fault)?;
            for (i, to) in buf[done..done + n].iter_mut().enumerate() {
                *to = words[(skip + i) / 4].to_le_bytes()[(skip + i) % 4];
            }
            (at, skip, done) = (at + 256, 0, done + n);
        }
        Ok(())
    }
    async fn write(&mut self, offset: u32, block: &[u8; BLOCK]) -> Result<(), Fault> {
        (self.feed)();
        let at = PLACES[1 - self.running] + offset;
        let mut words = [0u32; BLOCK / 4];
        for (word, b) in words.iter_mut().zip(block.chunks_exact(4)) {
            *word = u32::from_le_bytes([b[0], b[1], b[2], b[3]]);
        }
        // SAFETY: the program that runs is in the other place
        unsafe {
            let mut flash = self.flash.borrow_mut();
            if offset % SECTOR == 0 {
                flash.erase(at, at + SECTOR).map_err(|_| Fault)?;
            }
            flash.write(at, &words).map_err(|_| Fault)
        }
    }
    async fn install(&mut self) -> Result<(), Fault> {
        let to = 1 - self.running as u32;
        let (i, last) = self.newest().map_or((0, 0), |(i, n)| (1 - i, n.number));
        let number = last + if last % 2 == to { 1 } else { 2 };
        self.put(i, Note { number, state: NEW })
    }
    async fn confirm(&mut self) -> Result<(), Fault> {
        let (i, note) = self.newest().ok_or(Fault)?;
        self.put(i, Note { state: VALID, ..note })
    }
}

/// The place this program runs from: where the flash is that its constants are read from
fn running() -> usize {
    let at = flash::flash_mmu_drom_entries().find_map(flash::flash_mmu_entry_offset);
    (at.unwrap_or(0) >= PLACES[1]) as usize
}

// ---- the settings' part of the flash: the last two sectors of the partition "craft"

const SETTINGS: u32 = 0x3f_e000;
const SETTINGS_SIZE: u32 = 2 * SECTOR;

struct Area<'a>(&'a RefCell<Flash<'static, Blocking>>);

#[derive(Debug)]
struct AreaFault;
impl NorFlashError for AreaFault {
    fn kind(&self) -> NorFlashErrorKind {
        NorFlashErrorKind::Other
    }
}
impl ErrorType for Area<'_> {
    type Error = AreaFault;
}
impl Area<'_> {
    fn has(at: u32, len: usize) -> Result<(), AreaFault> {
        if at as usize + len <= SETTINGS_SIZE as usize { Ok(()) } else { Err(AreaFault) }
    }
}
impl ReadNorFlash for Area<'_> {
    const READ_SIZE: usize = 4;
    fn read(&mut self, offset: u32, bytes: &mut [u8]) -> Result<(), AreaFault> {
        Self::has(offset, bytes.len())?;
        let mut flash = self.0.borrow_mut();
        for (i, part) in bytes.chunks_mut(64).enumerate() {
            let mut words = [0u32; 16];
            let words = &mut words[..part.len().div_ceil(4)];
            flash.read(SETTINGS + offset + i as u32 * 64, words).map_err(|_| AreaFault)?;
            for (to, word) in part.chunks_mut(4).zip(words) {
                to.copy_from_slice(&word.to_le_bytes()[..to.len()]);
            }
        }
        Ok(())
    }
    fn capacity(&self) -> usize {
        SETTINGS_SIZE as usize
    }
}
impl NorFlash for Area<'_> {
    const WRITE_SIZE: usize = 4;
    const ERASE_SIZE: usize = SECTOR as usize;
    fn erase(&mut self, from: u32, to: u32) -> Result<(), AreaFault> {
        Self::has(from, to.saturating_sub(from) as usize)?;
        // SAFETY: nothing of the program is there
        unsafe { self.0.borrow_mut().erase(SETTINGS + from, SETTINGS + to) }.map_err(|_| AreaFault)
    }
    fn write(&mut self, offset: u32, bytes: &[u8]) -> Result<(), AreaFault> {
        Self::has(offset, bytes.len())?;
        let mut flash = self.0.borrow_mut();
        for (i, part) in bytes.chunks(64).enumerate() {
            let mut words = [u32::MAX; 16];
            for (word, b) in words.iter_mut().zip(part.chunks_exact(4)) {
                *word = u32::from_le_bytes([b[0], b[1], b[2], b[3]]);
            }
            // SAFETY: as above
            unsafe { flash.write(SETTINGS + offset + i as u32 * 64, &words[..part.len() / 4]) }.map_err(|_| AreaFault)?;
        }
        Ok(())
    }
}

/// The chip's random bits
pub(crate) fn random(bytes: &mut [u8]) {
    esp_hal::rng::Rng::new().read(bytes);
}

// ---- the serial port

#[cfg(not(feature = "maker_esp32"))]
type Port = esp_hal::usb::usb_serial_jtag::UsbSerialJtag<'static, Blocking>;
#[cfg(feature = "maker_esp32")]
type Port = esp_hal::uart::Uart<'static, Blocking>;

struct Serial {
    port: Port,
    /// The computer does not read: it is waited for once, not at every line
    stuck: bool,
}

impl Serial {
    /// Until it is done, or 200 ms have gone without a step forward
    async fn patiently(&mut self, mut step: impl FnMut(&mut Port) -> Poll<bool>) -> bool {
        let mut from = crate::ms();
        poll_fn(|_| match step(&mut self.port) {
            Poll::Ready(true) => Poll::Ready(true),
            Poll::Ready(false) => {
                from = crate::ms();
                Poll::Pending
            }
            Poll::Pending if self.stuck || crate::ms().wrapping_sub(from) > 200 => Poll::Ready(false),
            Poll::Pending => Poll::Pending,
        })
        .await
    }
}

impl Link for Serial {
    async fn next(&mut self, buf: &mut [u8; 64]) -> Event {
        poll_fn(|_| match self.port.read_buffered(buf) {
            Ok(n) if n > 0 => Poll::Ready(Event::Bytes(n)),
            _ => Poll::Pending,
        })
        .await
    }
    async fn write(&mut self, data: &[u8]) {
        let mut sent = 0;
        let all = self
            .patiently(|port| {
                if sent == data.len() {
                    return Poll::Ready(true);
                }
                if !port.write_ready() {
                    return Poll::Pending;
                }
                sent += port.write(&data[sent..]).unwrap_or(0); // there is room: it does not wait
                Poll::Ready(false)
            })
            .await;
        #[cfg(not(feature = "maker_esp32"))]
        let all = all && self.patiently(|port| if port.try_flush() { Poll::Ready(true) } else { Poll::Pending }).await;
        self.stuck = !all;
    }
}

// ---- craftcore's side

/// The program has panicked, or run into a fault: it starts again
pub(crate) fn crashed() -> ! {
    esp_hal::system::software_reset()
}

/// What the core comes to at a fault: a build without texts ends there at a panic too
#[cfg_attr(target_arch = "riscv32", unsafe(export_name = "ExceptionHandler"))]
#[cfg_attr(target_arch = "xtensa", unsafe(export_name = "__user_exception"), unsafe(link_section = ".rwtext"))]
unsafe extern "C" fn fault() -> ! {
    crashed()
}

struct Board<'a> {
    dog: &'a RefCell<Rwdt>,
    update: Update<Places<'a>>,
    wifi: crate::wifi::Settings<Area<'a>>,
    /// The board's name on the network
    host: Str<32>,
    /// and in the air
    ble_name: Str<32>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..6].copy_from_slice(esp_hal::efuse::base_mac_address().as_bytes());
        6
    }
    fn reboot(&mut self) {
        let from = crate::ms();
        while crate::ms().wrapping_sub(from) < 50 {} // the answer goes out
        esp_hal::system::software_reset();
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
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if let Some(a) = craftcore::is_cmd(line, "ble") {
            self.wifi.ble(a, self.ble_name.as_str(), reply).await;
            return true;
        }
        let Some(a) = craftcore::is_cmd(line, "wifi") else { return false };
        self.wifi.command(a, self.host.as_str(), reply).await;
        true
    }
    fn help(&self) -> &str {
        "++wifi [NAME PASSWORD | off]  ++ble [on | off]  "
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        if !reply.trusted() && !matches!(args, None | Some("status" | "verify")) {
            return crate::ble::refuse(reply, "the program");
        }
        self.update.command(args, reply).await
    }
}

impl Chip for Board<'_> {
    fn feed(&mut self) {
        self.dog.borrow_mut().feed();
        // an installation was asked for, or a trial ran out: the bootloader does the rest
        if self.update.poll(crate::ms()) {
            self.reboot();
        }
    }
}

/// What [`main!`](crate::main) starts.
#[doc(hidden)]
pub fn start<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) -> ! {
    block_on(run(name, version, device, app));
    unreachable!()
}

async fn run<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) {
    let p = esp_hal::init(esp_hal::Config::default().with_cpu_clock(esp_hal::clock::CpuClock::max()));
    let mut dog = Rtc::new(p.RTC_TIMER).rwdt;
    dog.enable();
    dog.set_timeout(RwdtStage::Stage0, DOG);
    let dog = RefCell::new(dog);
    let feed = || dog.borrow_mut().feed();

    if let Some((n, _)) = LED {
        led(false);
        pin_mode(n, true, crate::Pull::None);
    }
    pin_mode(BUTTON, false, crate::Pull::Up);

    #[cfg(feature = "feather_esp32s3")]
    let port = Port::new(p.USB_DEVICE, p.GPIO20, p.GPIO19, Default::default());
    #[cfg(feature = "xiao_esp32c3")]
    let port = Port::new(p.USB_DEVICE, p.GPIO19, p.GPIO18, Default::default());
    #[cfg(feature = "xiao_esp32c6")]
    let port = Port::new(p.USB_DEVICE, p.GPIO13, p.GPIO12, Default::default());
    #[cfg(feature = "maker_esp32")]
    let port = Port::new(p.UART0, Default::default()).map(|uart| uart.with_rx(p.GPIO3).with_tx(p.GPIO1));
    let (Ok(port), Ok(flash)) = (port, Flash::new(p.FLASH, flash::Config::default())) else { crashed() };

    let flash = RefCell::new(flash);
    let mut update = Update::new(Places { flash: &flash, running: running(), feed: &feed }, FW, version, BOARD);
    update.start().await;
    let info = Info { name, title: name, what: name, fw: FW, version: version_text(version) };
    let mut wifi = crate::wifi::Settings::new(Area(&flash), esp_hal::efuse::base_mac_address().as_bytes());
    wifi.start().await;
    let mut craft = Craft::new(info, Board { dog: &dog, update, wifi, host: Str::new(), ble_name: Str::new() }, device);
    // What the network calls the board, and its answer to who is there
    let (mut host, mut id) = (Str::<32>::new(), Str::<96>::new());
    let _ = host.write_str(craft.name());
    let _ = craft.id_line(&mut id);
    craft.platform.host = host;
    let mut full = Str::<32>::new();
    let _ = full.write_str(craft.ble_name());
    craft.platform.ble_name = full;
    let mut serial = Serial { port, stuck: false };
    let radio = crate::radio::run(crate::radio::Parts { radio: p.WIFI, ble: p.BT, timer: p.TIMG0 }, host.as_str(), id.as_str(), name, full.as_str());
    join3(lines(&mut serial, &mut craft), app, radio).await;
}
