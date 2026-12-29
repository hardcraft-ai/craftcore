// SPDX-License-Identifier: Apache-2.0
//! The boards with an RP2040: a Raspberry Pi Pico, a Pico W, a Pimoroni Tiny 2040.
use core::cell::{Cell, RefCell};
use core::fmt::Write as _;
use core::future::Future;
use core::pin::pin;
use core::sync::atomic::{AtomicBool, Ordering::Relaxed};
use core::task::{Context, Poll, RawWaker, RawWakerVTable, Waker};

use craftcore::fw::Update;
use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink, Str};
use craftcore_boot::layout::RP2040_2M as LAYOUT;
use craftcore_boot::BootSlots;
use embassy_futures::join::join3;
use embassy_futures::select::{select4, Either4};
use embassy_rp::adc::{self, Adc};
use embassy_rp::flash::{Blocking, Flash};
use embassy_rp::gpio::{AnyPin, Flex, Pull};
use embassy_rp::peripherals::{ADC, ADC_TEMP_SENSOR, BOOTSEL, FLASH, USB};
use embassy_rp::usb::{Driver, InterruptHandler};
use embassy_rp::watchdog::Watchdog;
use embassy_rp::{bind_interrupts, pac, rom_data};
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embassy_usb::class::cdc_acm::{self, CdcAcmClass};
use embassy_usb::Builder;

#[cfg(not(any(feature = "pico", feature = "pico_w", feature = "tiny2040")))]
compile_error!("choose the board: --features pico, pico_w or tiny2040");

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

/// The LED's pin, and the level that lights it: a Pico's green one, a Tiny 2040's green one of three. A Pico W's is on
/// its radio chip
#[cfg(feature = "tiny2040")]
const LED: (u8, bool) = (19, false);
#[cfg(feature = "pico")]
const LED: (u8, bool) = (25, true);

/// The pins that are the board's own: the LED, or what goes to the radio chip
#[cfg(not(feature = "pico_w"))]
const TAKEN: &[u8] = &[LED.0];
#[cfg(feature = "pico_w")]
const TAKEN: &[u8] = &[23, 24, 25, 29];

/// The board's name in an update file: an image built for another board, or by the C craftcore, is refused
#[cfg(feature = "tiny2040")]
const TARGET: &str = "tiny2040_rust";
#[cfg(feature = "pico_w")]
const TARGET: &str = "pico_w_rust";
#[cfg(feature = "pico")]
const TARGET: &str = "pico_rust";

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
const FLASH_SIZE: usize = 2 * 1024 * 1024;
type PicoFlash = Flash<'static, FLASH, Blocking, FLASH_SIZE>;

static LED_ON: AtomicBool = AtomicBool::new(false);

/// The board's LED.
pub fn led(on: bool) {
    #[cfg(not(feature = "pico_w"))]
    {
        let sio = pac::SIO.gpio_out(0);
        if on == LED.1 {
            sio.value_set().write_value(1 << LED.0);
        } else {
            sio.value_clr().write_value(1 << LED.0);
        }
    }
    LED_ON.store(on, Relaxed);
    #[cfg(feature = "pico_w")]
    cortex_m::asm::sev(); // the radio's future looks at it on the next round
}

pub fn led_state() -> bool {
    LED_ON.load(Relaxed)
}

#[cfg(not(feature = "pico_w"))]
fn led_init() {
    led(false);
    pac::IO_BANK0.gpio(LED.0 as usize).ctrl().write(|w| w.set_funcsel(5)); // the program's own (SIO)
    pac::SIO.gpio_oe(0).value_set().write_value(1 << LED.0);
}

/// The board's button, BOOTSEL: true while pressed.
pub fn button() -> bool {
    // SAFETY: one core, and the read is over before anything else runs
    embassy_rp::bootsel::is_bootsel_pressed(unsafe { BOOTSEL::steal() })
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

fn number(name: &str) -> Option<u8> {
    let n: u8 = name.strip_prefix("GP")?.parse().ok()?;
    (n < 30 && !TAKEN.contains(&n)).then_some(n)
}

/// A free pin by its name, "GP15", to use as an input or an output.
pub fn pin(name: &str) -> Option<Flex<'static>> {
    // SAFETY: the pin is not the board's own; two takers of the same one is the program's own business
    Some(Flex::new(unsafe { AnyPin::steal(number(name)?) }))
}

/// The voltage of an analog pin, "GP26" to "GP28", in millivolts.
pub fn millivolts(name: &str) -> Option<u32> {
    use embassy_rp::peripherals::{PIN_26, PIN_27, PIN_28};
    // SAFETY: as in pin()
    Some(measure(unsafe {
        match number(name)? {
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
    #[cfg(feature = "pico_w")]
    wifi: crate::net::Settings<craftcore_boot::Part<'a, PicoFlash>>,
    #[cfg(feature = "pico_w")]
    host: Str<32>,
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
        #[cfg(feature = "pico_w")]
        if let Some(a) = is_cmd(line, "wifi") {
            self.wifi.command(a, self.host.as_str(), reply).await;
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
        #[cfg(feature = "pico_w")]
        return "++wifi [NAME PASSWORD | off]  ++bootsel (to the board's own USB drive)  ";
        #[cfg(not(feature = "pico_w"))]
        "++bootsel (to the board's own USB drive)  "
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.update.command(args, reply).await
    }
}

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

/// Runs a future to its end, asleep while it waits. Every interrupt wakes the core (it sets the event that `wfe` waits
/// for), and so does a waker called from the program itself.
fn block_on<F: Future>(future: F) -> F::Output {
    static VTABLE: RawWakerVTable =
        RawWakerVTable::new(|p| RawWaker::new(p, &VTABLE), |_| cortex_m::asm::sev(), |_| cortex_m::asm::sev(), |_| {});
    let mut future = pin!(future);
    // SAFETY: the waker has no data, and its functions only signal the core
    let waker = unsafe { Waker::from_raw(RawWaker::new(core::ptr::null(), &VTABLE)) };
    let mut cx = Context::from_waker(&waker);
    loop {
        if let Poll::Ready(v) = future.as_mut().poll(&mut cx) {
            return v;
        }
        cortex_m::asm::wfe();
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
    #[cfg(not(feature = "pico_w"))]
    led_init();

    // The board's unique id is its flash chip's
    let mut uid = [0u8; 8];
    let mut flash: PicoFlash = Flash::new_blocking(p.FLASH);
    let _ = flash.blocking_unique_id(&mut uid);

    // Firmware update (++fw): the two slots are in the same flash
    const FW: &str = "fw-pico";
    let flash = RefCell::new(flash);
    let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), FW, version, TARGET);
    update.start().await;

    // The version as ++ver and ++id tell it says the board too: "0.1.0 (pico)"
    static VERSION: Text = Text(RefCell::new(Str::new()));
    let _ = write!(VERSION.0.borrow_mut(), "{version} ({BOARD})");
    // SAFETY: written above, once, and never again
    let version: &'static str = unsafe { (*VERSION.0.as_ptr()).as_str() };
    let info = Info { name, title: name, what: name, fw: FW, version };
    #[cfg(feature = "pico_w")]
    let wifi = {
        let mut wifi = crate::net::Settings::new(craftcore_boot::Part::new(&flash, LAYOUT.settings, &feed), &uid);
        wifi.start().await;
        wifi
    };
    let board = Board {
        dog: &dog,
        uid,
        bootsel: false,
        update,
        #[cfg(feature = "pico_w")]
        wifi,
        #[cfg(feature = "pico_w")]
        host: Str::new(),
    };
    let mut craft = Craft::new(info, board, device);
    // What the network calls the board, and its answer to who is there
    #[cfg(feature = "pico_w")]
    let (host, id) = {
        let (mut host, mut id) = (Str::<32>::new(), Str::<96>::new());
        let _ = host.write_str(craft.name());
        let _ = craft.id_line(&mut id);
        craft.platform.host = host;
        (host, id)
    };

    // USB: one serial port, numbered by the board's id as `++id` gives it
    let mut serial = Str::<32>::new();
    let _ = write!(serial, "{}", craft.serial());
    let mut config = embassy_usb::Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Hardcraft");
    config.product = Some(name);
    config.serial_number = Some(serial.as_str());
    config.max_power = if cfg!(feature = "pico_w") { 250 } else { 100 };
    let (mut config_desc, mut bos_desc, mut control_buf) = ([0u8; 128], [0u8; 16], [0u8; 64]);
    let mut state = cdc_acm::State::new();
    let mut builder =
        Builder::new(Driver::new(p.USB, Irqs), config, &mut config_desc, &mut bos_desc, &mut [], &mut control_buf);
    let (mut tx, mut rx, control) = CdcAcmClass::new(&mut builder, &mut state, PACKET as u16).split_with_control();
    let mut usb = builder.build();

    let going = Cell::new(false);
    let lines = async {
        let mut input = Input::<512>::new(true);
        let mut out = Out { buf: [0; 1024], len: 0 };
        let mut bytes = [0u8; PACKET];
        #[cfg(feature = "pico_w")]
        let (mut links, mut link_bytes) = (crate::net::Links::new(), [0u8; 128]);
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
            #[cfg(feature = "pico_w")]
            let network = crate::net::read(&mut link_bytes);
            #[cfg(not(feature = "pico_w"))]
            let network = core::future::pending::<()>();
            match select4(packet, Timer::after_millis(500), control.control_changed(), network).await {
                Either4::First(Ok(n)) => {
                    for &c in &bytes[..n] {
                        craft.feed(&mut input, c, &mut out).await;
                    }
                }
                // the computer has let go of it
                Either4::First(Err(_)) => Timer::after_millis(100).await,
                Either4::Second(()) => {}
                Either4::Third(()) => {
                    if rx.line_coding().data_rate() == BOOTSEL_BAUD {
                        bootsel();
                    }
                }
                #[cfg(feature = "pico_w")]
                Either4::Fourth((from, n)) => {
                    for &c in &link_bytes[..n] {
                        craft.feed(links.input(from), c, &mut out).await;
                    }
                    crate::net::reply(from, &out.buf[..out.len]).await;
                    out.len = 0;
                }
                #[cfg(not(feature = "pico_w"))]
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
    #[cfg(feature = "pico_w")]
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
            led_state,
        ),
    );
    join3(usb.run(), lines, app).await;
}

/// A text written once, at the start, before anything else could look at it
struct Text(RefCell<Str<40>>);
// SAFETY: one core, and written before the interrupts have anything to do with it
unsafe impl Sync for Text {}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    // A restart; the bootloader counts them, and after the third in a row the board waits in BOOTSEL. The watchdog's,
    // as ++rst: the processor's own would leave USB as it was, and the computer would not see the board go
    pac::WATCHDOG.ctrl().modify(|w| w.set_trigger(true));
    cortex_m::peripheral::SCB::sys_reset();
}
