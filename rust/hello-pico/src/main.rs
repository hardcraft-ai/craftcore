// SPDX-License-Identifier: Apache-2.0
//! hello on a Raspberry Pi Pico (RP2040), in Rust: craftcore's line protocol on the Pico's own USB, as a serial
//! port, and two commands of its own:
//!
//!   ++blink [ms]   blink the LED every ms milliseconds; 0 stops. Kept over a restart and an update
//!   ++bootsel      restart into the Pico's own USB drive, to put another program on it
//!
//! Any other line is answered with "hello, " and the line. The watchdog runs from the start.
//!
//! The program lives in slot A of the update bootloader (../boot-rp2040), which starts it, and `++fw` takes the
//! next one over the same USB port.
#![no_std]
#![no_main]

use core::cell::{Cell, RefCell};
use core::fmt::Write as _;

use craftcore::fw::Update;
use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink, Str};
use craftcore_boot::layout::RP2040_2M as LAYOUT;
use craftcore_boot::{BootSlots, Part};
use craftcore_store::Store;
use embassy_executor::Spawner;
use embassy_futures::join::join;
use embassy_futures::select::{select3, Either3};
use embassy_rp::flash::{Blocking, Flash};
use embassy_rp::gpio::{Level, Output};
use embassy_rp::peripherals::{FLASH, USB};
use embassy_rp::usb::{Driver, InterruptHandler};
use embassy_rp::watchdog::Watchdog;
use embassy_rp::{bind_interrupts, rom_data};
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embassy_usb::class::cdc_acm::{self, CdcAcmClass};
use embassy_usb::Builder;

bind_interrupts!(struct Irqs {
    USBCTRL_IRQ => InterruptHandler<USB>;
});

/// The ids the Pico SDK's own USB serial port has: a computer treats this program's port as it treats that one
const USB_VID: u16 = 0x2e8a;
const USB_PID: u16 = 0x000a;
/// A computer that sets this speed on the port asks for the boot ROM's drive, as the Pico SDK has it
const BOOTSEL_BAUD: u32 = 1200;
/// The board's name in an update file: an image built for another board is refused
const TARGET: &str = "pico_rust";
const FLASH_SIZE: usize = 2 * 1024 * 1024;
type PicoFlash = Flash<'static, FLASH, Blocking, FLASH_SIZE>;
/// A full speed USB packet
const PACKET: usize = 64;
/// The watchdog restarts a program that has not come round its main loop in this time
const DOG: Duration = Duration::from_secs(4);

struct Board<'a> {
    /// The green LED, on GPIO 25
    led: Output<'static>,
    dog: &'a RefCell<Watchdog>,
    uid: [u8; 8],
    /// Asked for by `++bootsel`: done once the answer has gone out
    bootsel: bool,
    update: Update<BootSlots<'a, PicoFlash>>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        out[..8].copy_from_slice(&self.uid);
        8
    }
    fn reboot(&mut self) {
        self.dog.borrow_mut().trigger_reset();
    }
    fn led(&mut self, on: bool) {
        self.led.set_level(if on { Level::High } else { Level::Low });
    }
    fn led_state(&self) -> bool {
        self.led.is_set_high()
    }
    fn ms(&self) -> Option<u32> {
        Some(Instant::now().as_millis() as u32)
    }
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if is_cmd(line, "bootsel").is_none() {
            return false;
        }
        if reply.trusted() {
            reply.text("ok, the Pico's drive comes up in a moment\n");
            self.bootsel = true;
        } else {
            reply.text("error: over USB or Bluetooth only\n");
        }
        true
    }
    fn help(&self) -> &str {
        "++bootsel (to the Pico's own USB drive)  "
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.update.command(args, reply).await
    }
}

struct Hello<'a> {
    blink_ms: u32,
    /// None: the settings' part of the flash could not be used
    store: Option<Store<Part<'a, PicoFlash>>>,
}

impl Device for Hello<'_> {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        let Some(a) = is_cmd(line, "blink") else { return false };
        match a {
            Some(a) => {
                self.blink_ms = craftcore::atoi(a).max(0) as u32;
                let stored = match self.store.as_mut() {
                    Some(store) => store.set_u32("blink", self.blink_ms).await.is_ok(),
                    None => false,
                };
                if !stored {
                    reply.text("error: not stored, it lasts until the next restart\n");
                }
            }
            None => reply.int(self.blink_ms as i32),
        }
        true
    }
    async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
        reply.text("hello, ");
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++blink [ms] (kept over a restart)\n"
    }
}

const INFO: Info = Info {
    name: "hello",
    title: "Hello",
    what: "Hello on a Pico, in Rust",
    fw: "fw-rust-pico",
    version: env!("CARGO_PKG_VERSION"),
};

/// The replies to a line, kept until USB has taken them
struct Out {
    buf: [u8; 1024],
    len: usize,
}

impl Sink for Out {
    fn out(&mut self, data: &[u8]) {
        let n = data.len().min(self.buf.len() - self.len);
        self.buf[self.len..self.len + n].copy_from_slice(&data[..n]);
        self.len += n;
    }
}

/// Tells whether a computer has taken the device into use
struct Seen<'a>(&'a Cell<bool>);

impl embassy_usb::Handler for Seen<'_> {
    fn configured(&mut self, configured: bool) {
        self.0.set(configured);
    }
}

/// Into the boot ROM's USB drive (BOOTSEL), both of its interfaces on and no LED for its activity
fn bootsel() -> ! {
    rom_data::reset_to_usb_boot(0, 0);
    loop {
        cortex_m::asm::nop();
    }
}

#[embassy_executor::main]
async fn main(_spawner: Spawner) {
    let p = embassy_rp::init(Default::default());
    // The bootloader started the watchdog; from here on it has four seconds
    let dog = RefCell::new(Watchdog::new(p.WATCHDOG));
    dog.borrow_mut().start(DOG);
    let feed = || dog.borrow_mut().feed(DOG);

    // The board's unique id is its flash chip's
    let mut uid = [0u8; 8];
    let mut flash: PicoFlash = Flash::new_blocking(p.FLASH);
    let _ = flash.blocking_unique_id(&mut uid);

    // Firmware update: the two slots are in the same flash, and so are the settings, which an update leaves alone
    let flash = RefCell::new(flash);
    let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), INFO.fw, INFO.version, TARGET);
    update.start().await;
    let mut store = Store::new(Part::new(&flash, LAYOUT.settings, &feed)).ok();
    let blink_ms = match store.as_mut() {
        Some(store) => store.get_u32("blink").await.ok().flatten().unwrap_or(0),
        None => 0,
    };

    let board = Board { led: Output::new(p.PIN_25, Level::Low), dog: &dog, uid, bootsel: false, update };
    let mut craft = Craft::new(INFO, board, Hello { blink_ms, store });

    // USB: one serial port, numbered by the board's id as `++id` gives it
    let mut serial = Str::<32>::new();
    let _ = write!(serial, "{}", craft.serial());
    let mut config = embassy_usb::Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Hardcraft");
    config.product = Some("Hardcraft hello");
    config.serial_number = Some(serial.as_str());
    config.max_power = 100;
    let (mut config_desc, mut bos_desc, mut control_buf) = ([0u8; 128], [0u8; 16], [0u8; 64]);
    let mut state = cdc_acm::State::new();
    let seen = Cell::new(false);
    let mut handler = Seen(&seen);
    let mut builder =
        Builder::new(Driver::new(p.USB, Irqs), config, &mut config_desc, &mut bos_desc, &mut [], &mut control_buf);
    builder.handler(&mut handler);
    let (mut tx, mut rx, control) = CdcAcmClass::new(&mut builder, &mut state, PACKET as u16).split_with_control();
    let mut usb = builder.build();

    let lines = async {
        let mut input = Input::<512>::new(true);
        let mut out = Out { buf: [0; 1024], len: 0 };
        let mut bytes = [0u8; PACKET];
        let mut blink_at = Instant::now();
        loop {
            feed();
            // an installation was asked for, or a trial ran out: the bootloader does the rest
            if craft.platform.update.poll(Instant::now().as_millis() as u32) {
                Timer::after_millis(100).await;
                craft.platform.reboot();
            }
            // a computer has the device in use: the bootloader's count of starts that none did begins again
            #[cfg(feature = "rescue")]
            if seen.get() {
                dog.borrow_mut().set_scratch(0, 0);
            } else if Instant::now().as_secs() >= 15 {
                bootsel();
            }
            // Twice a second at least, whatever the blink period: the watchdog is fed here
            let idle = Instant::now() + Duration::from_millis(500);
            let wake = if craft.device.blink_ms > 0 { blink_at.min(idle) } else { idle };
            match select3(rx.read_packet(&mut bytes), Timer::at(wake), control.control_changed()).await {
                Either3::First(Ok(n)) => {
                    for &c in &bytes[..n] {
                        craft.feed(&mut input, c, &mut out).await;
                    }
                }
                // no computer has the device in use: nothing to read until one does
                Either3::First(Err(_)) => Timer::after_millis(100).await,
                Either3::Second(()) => {}
                Either3::Third(()) => {
                    if rx.line_coding().data_rate() == BOOTSEL_BAUD {
                        bootsel();
                    }
                }
            }
            if craft.device.blink_ms > 0 && Instant::now() >= blink_at {
                let on = craft.platform.led_state();
                craft.platform.led(!on);
                blink_at = Instant::now() + Duration::from_millis(craft.device.blink_ms as u64);
            }
            if out.len > 0 {
                // a computer that has stopped reading does not stop the device: what it did not take is dropped
                let _ = with_timeout(Duration::from_millis(500), async {
                    for packet in out.buf[..out.len].chunks(PACKET) {
                        let _ = tx.write_packet(packet).await;
                    }
                    // a last packet that is full is followed by an empty one, or the computer waits for more
                    if out.len.is_multiple_of(PACKET) {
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
    join(usb.run(), lines).await;
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    // Nothing to tell it to: with `rescue` the boot ROM's drive, without it a restart
    #[cfg(feature = "rescue")]
    bootsel();
    #[cfg(not(feature = "rescue"))]
    cortex_m::peripheral::SCB::sys_reset();
}
