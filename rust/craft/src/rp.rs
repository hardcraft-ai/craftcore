// SPDX-License-Identifier: Apache-2.0
//! The boards with an RP2040 (a Raspberry Pi Pico, a Pico W, a Pimoroni Tiny 2040) or an RP2350 (a Pico 2, a Pico 2 W).
use core::cell::{Cell, RefCell};
use core::fmt::Write as _;
use core::future::Future;
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};

use crate::link::{block_on, version_text, Out, OUT};

use craftcore::fw::Update;
use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Str};
#[cfg(feature = "rp2040")]
use craftcore_boot::layout::RP2040_2M as LAYOUT;
#[cfg(feature = "rp2350")]
use craftcore_boot::layout::RP2350_4M as LAYOUT;
use craftcore_boot::BootSlots;
use embassy_futures::join::join3;
use embassy_futures::select::{select4, Either4};
use embassy_rp::adc::{self, Adc};
use embassy_rp::flash::{Blocking, Flash};
use embassy_rp::gpio::{AnyPin, Flex, Pull};
#[cfg(feature = "rp2040")]
use embassy_rp::peripherals::BOOTSEL;
use embassy_rp::peripherals::{ADC, ADC_TEMP_SENSOR, FLASH, USB};
use embassy_rp::usb::{Driver, InterruptHandler};
use embassy_rp::watchdog::Watchdog;
use embassy_rp::{bind_interrupts, pac, rom_data};
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embassy_usb::class::cdc_acm::{self, CdcAcmClass};
use embassy_usb::Builder;

#[cfg(not(any(feature = "pico", feature = "pico_w", feature = "tiny2040", feature = "pico2", feature = "pico2_w")))]
compile_error!("choose the board: --features pico, pico_w, tiny2040, pico2 or pico2_w");

bind_interrupts!(struct Irqs {
    USBCTRL_IRQ => InterruptHandler<USB>;
});

/// The board's id, as the console and the IDE have it.
#[cfg(feature = "tiny2040")]
pub const BOARD: &str = "tiny2040";
#[cfg(feature = "pico_w")]
pub const BOARD: &str = "pico_w";
#[cfg(feature = "pico")]
pub const BOARD: &str = "pico";
#[cfg(feature = "pico2")]
pub const BOARD: &str = "pico2";
#[cfg(feature = "pico2_w")]
pub const BOARD: &str = "pico2_w";

/// The LED's pin, and the level that lights it: a Pico's green one, a Tiny 2040's green one of three. A W's is on its
/// radio chip
#[cfg(feature = "tiny2040")]
const LED: (u8, bool) = (19, false);
#[cfg(any(feature = "pico", feature = "pico2"))]
const LED: (u8, bool) = (25, true);

/// The pins that are the board's own: the LED, or what goes to the radio chip
#[cfg(not(feature = "wifi"))]
const TAKEN: &[u8] = &[LED.0];
#[cfg(feature = "wifi")]
const TAKEN: &[u8] = &[23, 24, 25, 29];

/// The board's name in an update file: an image built for another board, or by the C craftcore, is refused
#[cfg(feature = "tiny2040")]
const TARGET: &str = "tiny2040_rust";
#[cfg(feature = "pico_w")]
const TARGET: &str = "pico_w_rust";
#[cfg(feature = "pico")]
const TARGET: &str = "pico_rust";
#[cfg(feature = "pico2")]
const TARGET: &str = "pico2_rust";
#[cfg(feature = "pico2_w")]
const TARGET: &str = "pico2_w_rust";

/// The ids the Pico SDK's own USB serial port has: a computer treats this program's port as it treats that one
const USB_VID: u16 = 0x2e8a;
const USB_PID: u16 = 0x000a;
/// A computer that sets this speed on the port asks for the boot ROM's drive, as the Pico SDK has it
const BOOTSEL_BAUD: u32 = 1200;
/// A full speed USB packet
const PACKET: usize = 64;
/// The watchdog restarts a program that has not come round its main loop in this time
const DOG: Duration = Duration::from_secs(8);
/// A program that has run this long has got going: the bootloader's count of restarts begins anew
const GOING: Duration = Duration::from_secs(10);
const FLASH_SIZE: usize = if cfg!(feature = "rp2350") { 4 } else { 2 } * 1024 * 1024;
type PicoFlash = Flash<'static, FLASH, Blocking, FLASH_SIZE>;

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED.
pub fn led(on: bool) {
    #[cfg(not(feature = "wifi"))]
    {
        let sio = pac::SIO.gpio_out(0);
        if on == LED.1 {
            sio.value_set().write_value(1 << LED.0);
        } else {
            sio.value_clr().write_value(1 << LED.0);
        }
    }
    LED_ON.store(on, Relaxed);
    #[cfg(feature = "wifi")]
    cortex_m::asm::sev(); // the radio's future looks at it on the next round
}

pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}

#[cfg(not(feature = "wifi"))]
fn led_init() {
    led(false);
    #[cfg(feature = "rp2350")]
    pac::PADS_BANK0.gpio(LED.0 as usize).modify(|w| w.set_iso(false)); // its pins start cut off from the chip
    pac::IO_BANK0.gpio(LED.0 as usize).ctrl().write(|w| w.set_funcsel(5)); // the program's own (SIO)
    pac::SIO.gpio_oe(0).value_set().write_value(1 << LED.0);
}

/// The board's button, BOOTSEL: true while pressed.
pub fn button() -> bool {
    #[cfg(feature = "rp2040")]
    // SAFETY: one core, and the read is over before anything else runs
    return embassy_rp::bootsel::is_bootsel_pressed(unsafe { BOOTSEL::steal() });
    #[cfg(feature = "rp2350")]
    cortex_m::interrupt::free(|_| {
        // The button is on the flash's select line: nobody may read the flash meanwhile. The one core is here, and the
        // DMA (the radio's firmware goes that way) is waited for
        for n in 0..16 {
            let channel = pac::DMA.ch(n);
            while channel.read_addr().read() < 0x2000_0000 && channel.ctrl_trig().read().busy() {}
        }
        while pac::XIP_CTRL.stream_ctr().read().0 > 0 {}
        // SAFETY: the flash is idle and stays so
        let status = unsafe { select_line() };
        status & (1 << 17) == 0 // INFROMPAD: low while pressed
    })
}

/// The status of the flash's select line while the chip lets go of it: embassy-rp's `bootsel`, which has this for an
/// RP2040 only, with the RP2350's registers. In RAM, as the flash cannot be read meanwhile.
///
/// # Safety
///
/// Nothing may read the flash before this is over.
#[cfg(feature = "rp2350")]
#[inline(never)]
#[link_section = ".data.ram_func"]
unsafe fn select_line() -> u32 {
    const SS: usize = 3; // of IO_QSPI: after USB's two and the clock
    let status: u32;
    core::arch::asm!(
        "ldr {before}, [{ss}, #4]",
        "str {value}, [{ss}, #4]", // the output off: the button's 1 kilohm pulls the line down, or its pull-up lifts it
        "2:", // it settles: some 12 000 cycles, 80 microseconds
        "subs {value}, #8",
        "bne 2b",
        "ldr {value}, [{ss}]",
        "str {before}, [{ss}, #4]",
        "dsb",
        ss = in(reg) pac::IO_QSPI.gpio(SS).as_ptr(),
        before = out(reg) _,
        value = inout(reg) 2 << 14 => status, // OEOVER: disable; and what the wait counts down from
        options(nostack),
    );
    status
}

fn measure(mut channel: adc::Channel<'_>) -> u32 {
    // SAFETY: the converter is this function's only, taken and let go here
    let mut adc = Adc::new_blocking(unsafe { ADC::steal() }, adc::Config::default());
    let mut sum = 0;
    for _ in 0..16 {
        sum += adc.blocking_read(&mut channel).unwrap_or(0) as u32;
    }
    sum * 3300 / 4096 / 16 // millivolts, against the 3.3 V supply
}

/// The chip's own temperature, in tenths of a degree Celsius.
pub fn temperature() -> i32 {
    // SAFETY: as in measure()
    let mv = measure(adc::Channel::new_temp_sensor(unsafe { ADC_TEMP_SENSOR::steal() })) as i32;
    270 - (mv - 706) * 10_000 / 1721 // the datasheet's: 27 °C at 0.706 V, -1.721 mV a degree
}

pub(crate) fn pin_number(name: &str) -> Option<u8> {
    let n: u8 = name.strip_prefix("GP")?.parse().ok()?;
    (n < 30 && !TAKEN.contains(&n)).then_some(n)
}

/// A pin to try things with, and the ones that measure a voltage, for a program's own texts.
pub const A_PIN: &str = "GP15";
pub const ANALOG_PINS: &str = "GP26, GP27 or GP28";

pub(crate) fn pin_is_output(n: u8) -> bool {
    pac::IO_BANK0.gpio(n as usize).ctrl().read().funcsel() == 5 && pac::SIO.gpio_oe(0).value().read() & (1 << n) != 0
}
pub(crate) fn pin_mode(n: u8, out: bool, pull: crate::Pull) {
    // SAFETY: the pin is not the board's own; two takers of the same one is the program's own business
    let mut pin = Flex::new(unsafe { AnyPin::steal(n) });
    pin.set_pull(match pull {
        crate::Pull::None => Pull::None,
        crate::Pull::Up => Pull::Up,
        crate::Pull::Down => Pull::Down,
    });
    if out {
        pin.set_as_output();
    } else {
        pin.set_as_input();
    }
    core::mem::forget(pin); // it stays so
}
pub(crate) fn pin_write(n: u8, high: bool) {
    let out = pac::SIO.gpio_out(0);
    if high {
        out.value_set().write_value(1 << n);
    } else {
        out.value_clr().write_value(1 << n);
    }
}
pub(crate) fn pin_read(n: u8) -> bool {
    pac::SIO.gpio_in(0).read() & (1 << n) != 0
}

/// The voltage of an analog pin, "GP26" to "GP28", in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    use embassy_rp::peripherals::{PIN_26, PIN_27, PIN_28};
    // SAFETY: as in pin()
    Some(measure(unsafe {
        match pin_number(name)? {
            26 => adc::Channel::new_pin(PIN_26::steal(), Pull::None),
            27 => adc::Channel::new_pin(PIN_27::steal(), Pull::None),
            28 => adc::Channel::new_pin(PIN_28::steal(), Pull::None),
            _ => return None,
        }
    }))
}

/// Into the boot ROM's USB drive (BOOTSEL), both of its interfaces on and no LED for its activity.
pub fn bootsel() -> ! {
    rom_data::reset_to_usb_boot(0, 0);
    loop {
        cortex_m::asm::nop();
    }
}

struct Board<'a> {
    dog: &'a RefCell<Watchdog>,
    uid: [u8; 8],
    /// Asked for by `++bootsel`: done once the answer has gone out
    bootsel: bool,
    update: Update<BootSlots<'a, PicoFlash>>,
    #[cfg(feature = "wifi")]
    wifi: crate::wifi::Settings<craftcore_boot::Part<'a, PicoFlash>>,
    #[cfg(feature = "wifi")]
    host: Str<32>,
    /// The board's name in the air
    #[cfg(feature = "ble")]
    ble_name: Str<32>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..8].copy_from_slice(&self.uid);
        8
    }
    fn reboot(&mut self) {
        let mut dog = self.dog.borrow_mut();
        dog.set_scratch(0, 0); // asked for: not one of the restarts the bootloader counts
        dog.trigger_reset();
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
        #[cfg(feature = "wifi")]
        if let Some(a) = is_cmd(line, "wifi") {
            self.wifi.command(a, self.host.as_str(), reply).await;
            return true;
        }
        #[cfg(feature = "ble")]
        if let Some(a) = is_cmd(line, "ble") {
            self.wifi.ble(a, self.ble_name.as_str(), reply).await;
            return true;
        }
        if is_cmd(line, "bootsel").is_none() {
            return false;
        }
        if !reply.trusted() {
            reply.text("error: over USB only\n");
            return true;
        }
        reply.text("ok, the board's drive comes up in a moment\n");
        self.bootsel = true;
        true
    }
    fn help(&self) -> &str {
        #[cfg(feature = "ble")]
        return "++wifi [NAME PASSWORD | off]  ++ble [on | off]  ++bootsel (to the board's own USB drive)  ";
        #[cfg(all(feature = "wifi", not(feature = "ble")))]
        return "++wifi [NAME PASSWORD | off]  ++bootsel (to the board's own USB drive)  ";
        #[cfg(not(feature = "wifi"))]
        "++bootsel (to the board's own USB drive)  "
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        #[cfg(feature = "ble")]
        if !reply.trusted() && !matches!(args, None | Some("status" | "verify")) {
            return crate::ble::refuse(reply, "the program");
        }
        self.update.command(args, reply).await
    }
}

/// What [`main!`](crate::main) starts.
#[doc(hidden)]
pub fn start<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) -> ! {
    block_on(run(name, version, device, app));
    unreachable!()
}

async fn run<D: Device>(name: &'static str, version: &'static str, device: D, app: impl Future) {
    let p = embassy_rp::init(Default::default());
    // The bootloader started the watchdog; from here on it is this program's
    let dog = RefCell::new(Watchdog::new(p.WATCHDOG));
    dog.borrow_mut().start(DOG);
    let feed = || dog.borrow_mut().feed(DOG);
    #[cfg(not(feature = "wifi"))]
    led_init();

    // The board's unique id: an RP2040's flash chip has it, an RP2350 has its own. As the Pico SDK gives it, so that a
    // board is the same one whichever language its program is in
    #[cfg(feature = "rp2040")]
    let (flash, uid) = {
        let (mut flash, mut uid): (PicoFlash, _) = (Flash::new_blocking(p.FLASH), [0u8; 8]);
        let _ = flash.blocking_unique_id(&mut uid);
        (flash, uid)
    };
    #[cfg(feature = "rp2350")]
    let (flash, uid): (PicoFlash, _) = (Flash::new_blocking(p.FLASH), {
        const CHIP_INFO: u32 = 1; // gives four words: what was given, the package, the device's id, the wafer's
        let mut info = [0u32; 9];
        // SAFETY: the boot ROM's function writes at most the nine words it is told of
        let _ = unsafe { rom_data::get_sys_info(info.as_mut_ptr(), info.len(), CHIP_INFO) };
        (((info[3] as u64) << 32) | info[2] as u64).to_be_bytes()
    });

    // Firmware update (++fw): the two slots are in the same flash
    const FW: &str = "fw-pico";
    let flash = RefCell::new(flash);
    let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), FW, version, TARGET);
    update.start().await;

    let version = version_text(version);
    let info = Info { name, title: name, what: name, fw: FW, version };
    #[cfg(feature = "wifi")]
    let wifi = {
        let mut wifi = crate::wifi::Settings::new(craftcore_boot::Part::new(&flash, LAYOUT.settings, &feed), &uid);
        wifi.start().await;
        wifi
    };
    let board = Board {
        dog: &dog,
        uid,
        bootsel: false,
        update,
        #[cfg(feature = "wifi")]
        wifi,
        #[cfg(feature = "wifi")]
        host: Str::new(),
        #[cfg(feature = "ble")]
        ble_name: Str::new(),
    };
    let mut craft = Craft::new(info, board, device);
    // What the network calls the board, and its answer to who is there
    #[cfg(feature = "wifi")]
    let (host, id) = {
        let (mut host, mut id) = (Str::<32>::new(), Str::<96>::new());
        let _ = host.write_str(craft.name());
        let _ = craft.id_line(&mut id);
        craft.platform.host = host;
        (host, id)
    };
    #[cfg(feature = "ble")]
    let (full, radio_id) = {
        let (mut full, mut radio_id) = (Str::<32>::new(), [0u8; 6]);
        let _ = full.write_str(craft.ble_name());
        craft.platform.ble_name = full;
        radio_id.copy_from_slice(&uid[2..]);
        (full, radio_id)
    };

    // USB: one serial port, numbered by the board's id as `++id` gives it
    let mut serial = Str::<32>::new();
    let _ = write!(serial, "{}", craft.serial());
    let mut config = embassy_usb::Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Hardcraft");
    config.product = Some(name);
    config.serial_number = Some(serial.as_str());
    config.max_power = if cfg!(feature = "wifi") { 250 } else { 100 };
    let (mut config_desc, mut bos_desc, mut control_buf) = ([0u8; 128], [0u8; 16], [0u8; 64]);
    let mut state = cdc_acm::State::new();
    let mut builder =
        Builder::new(Driver::new(p.USB, Irqs), config, &mut config_desc, &mut bos_desc, &mut [], &mut control_buf);
    let (mut tx, mut rx, control) = CdcAcmClass::new(&mut builder, &mut state, PACKET as u16).split_with_control();
    let mut usb = builder.build();

    let going = Cell::new(false);
    let lines = async {
        let mut input = Input::<512>::new(true);
        let mut out = Out { buf: [0; OUT], len: 0 };
        let mut bytes = [0u8; PACKET];
        #[cfg(feature = "wifi")]
        let (mut links, mut link_bytes, mut teller) = (crate::net::Links::new(), [0u8; 128], crate::net::Teller::new());
        loop {
            feed();
            if !going.get() && Instant::now().as_ticks() >= GOING.as_ticks() {
                going.set(true);
                dog.borrow_mut().set_scratch(0, 0);
            }
            // an installation was asked for, or a trial ran out: the bootloader does the rest
            if craft.platform.update.poll(crate::ms()) {
                Timer::after_millis(100).await;
                craft.platform.reboot();
            }
            // nothing is read before a computer has the device in use
            let packet = async {
                rx.wait_connection().await;
                rx.read_packet(&mut bytes).await
            };
            #[cfg(feature = "wifi")]
            let network = crate::net::read(&mut link_bytes);
            #[cfg(not(feature = "wifi"))]
            let network = core::future::pending::<()>();
            match select4(packet, Timer::after_millis(500), control.control_changed(), network).await {
                Either4::First(Ok(n)) => {
                    #[cfg(feature = "wifi")]
                    teller.heard();
                    for &c in &bytes[..n] {
                        craft.feed(&mut input, c, &mut out).await;
                    }
                }
                // the computer has let go of it
                Either4::First(Err(_)) => Timer::after_millis(100).await,
                // it waits for a computer that listens
                #[cfg(feature = "wifi")]
                Either4::Second(()) if tx.dtr() => teller.tell(&mut out, craft.name()),
                Either4::Second(()) => {}
                Either4::Third(()) => {
                    if rx.line_coding().data_rate() == BOOTSEL_BAUD {
                        bootsel();
                    }
                }
                #[cfg(feature = "wifi")]
                Either4::Fourth((from, n)) => {
                    for &c in &link_bytes[..n] {
                        craft.feed(links.input(from), c, &mut out).await;
                    }
                    crate::net::reply(from, &out.buf[..out.len]).await;
                    out.len = 0;
                }
                #[cfg(not(feature = "wifi"))]
                Either4::Fourth(()) => {}
            }
            if out.len > 0 {
                // a computer that has stopped reading does not stop the device: what it did not take is dropped
                let _ = with_timeout(Duration::from_millis(500), async {
                    for packet in out.buf[..out.len].chunks(PACKET) {
                        let _ = tx.write_packet(packet).await;
                    }
                    // a last packet that is full is followed by an empty one, or the computer waits for more
                    if out.len % PACKET == 0 {
                        let _ = tx.write_packet(&[]).await;
                    }
                })
                .await;
                out.len = 0;
            }
            if craft.platform.bootsel {
                Timer::after_millis(100).await;
                bootsel();
            }
        }
    };
    #[cfg(feature = "wifi")]
    let app = embassy_futures::join::join(
        app,
        crate::radio::run(
            crate::radio::Parts {
                pio: p.PIO0,
                dma: p.DMA_CH0,
                power: p.PIN_23,
                data: p.PIN_24,
                select: p.PIN_25,
                clock: p.PIN_29,
            },
            host.as_str(),
            id.as_str(),
            #[cfg(feature = "ble")]
            crate::radio::Air { title: name, full: full.as_str(), uid: radio_id },
            led_state,
        ),
    );
    join3(usb.run(), lines, app).await;
}

/// The program has panicked, or run into a fault.
pub(crate) fn crashed() -> ! {
    // A restart; the bootloader counts them, and after the third in a row the board waits in BOOTSEL. The watchdog's,
    // as ++rst: the processor's own would leave USB as it was, and the computer would not see the board go
    pac::WATCHDOG.ctrl().modify(|w| w.set_trigger(true));
    cortex_m::peripheral::SCB::sys_reset();
}

/// The ring oscillator's random bits
#[cfg(feature = "wifi")]
pub(crate) fn random(bytes: &mut [u8]) {
    embassy_rp::clocks::RoscRng.fill_bytes(bytes);
}
