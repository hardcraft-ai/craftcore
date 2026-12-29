// SPDX-License-Identifier: Apache-2.0
//! hello on a Seeed LoRa-E5 mini (STM32WLE5JC), in Rust: craftcore's line protocol on the board's USB serial port
//! (115200 baud), and three commands of its own:
//!
//!   ++blink [ms]            blink the red LED every ms milliseconds; 0 stops. Kept over a restart and an update
//!   ++lora TEXT             send TEXT as one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm
//!   ++secret [TEXT | off]   keep TEXT sealed in the flash, as a network's password is kept; never shown again
//!
//! Any other line is answered with "hello, " and the line. The watchdog runs from the start.
//!
//! The program lives in slot A of the update bootloader (../boot-stm32wl), which starts it, and `++fw` takes the
//! next one over the same serial port.
#![no_std]
#![no_main]

mod radio;

use core::cell::RefCell;
use core::fmt::Write as _;

use craftcore::fw::Update;
use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink};
use craftcore_boot::layout::STM32WL_256K as LAYOUT;
use craftcore_boot::{BootSlots, Part};
use craftcore_store::{Fault, Random, Seal, Store};
use defmt::{info, warn};
use embassy_executor::Spawner;
use embassy_futures::select::{select, Either};
use embassy_stm32::flash::{Blocking, Flash};
use embassy_stm32::gpio::{Level, Output, Speed};
use embassy_stm32::rng::{self, Rng};
use embassy_stm32::spi::Spi;
use embassy_stm32::usart::{self, BufferedUart};
use embassy_stm32::wdg::IndependentWatchdog;
use embassy_stm32::{bind_interrupts, dma, peripherals};
use embassy_time::{with_timeout, Delay, Duration, Instant, Timer};
use embedded_io_async::{Read, Write};
use lora_phy::mod_params::{Bandwidth, CodingRate, RadioError, SpreadingFactor};
use lora_phy::sx126x::{self, Stm32wl, Sx126x, TcxoCtrlVoltage};
use lora_phy::LoRa;
use {defmt_rtt as _, panic_probe as _};

bind_interrupts!(struct Irqs {
    USART1 => usart::BufferedInterruptHandler<peripherals::USART1>;
    SUBGHZ_RADIO => radio::RadioIrq;
    RNG => rng::InterruptHandler<peripherals::RNG>;
    DMA1_CHANNEL1 => dma::InterruptHandler<peripherals::DMA1_CH1>;
    DMA1_CHANNEL2 => dma::InterruptHandler<peripherals::DMA1_CH2>;
});

const LORA_HZ: u32 = 868_100_000;
const LORA_DBM: i32 = 14;

/// The board's name in an update file: an image built for another board is refused
const TARGET: &str = "lora_e5_mini";

struct Board<'a> {
    /// The red LED, D5 on PB5: lit when the pin is low
    led: Output<'static>,
    update: Update<BootSlots<'a, Flash<'static, Blocking>>>,
}

impl Platform for Board<'_> {
    fn uid(&self, out: &mut [u8; 16]) -> usize {
        let uid = embassy_stm32::uid::uid();
        out[..uid.len()].copy_from_slice(&uid);
        uid.len()
    }
    fn reboot(&mut self) {
        cortex_m::peripheral::SCB::sys_reset();
    }
    fn led(&mut self, on: bool) {
        self.led.set_level(if on { Level::Low } else { Level::High });
    }
    fn led_state(&self) -> bool {
        self.led.is_set_low()
    }
    fn ms(&self) -> Option<u32> {
        Some(Instant::now().as_millis() as u32)
    }
    async fn fw(&mut self, args: Option<&str>, reply: &mut Reply<'_>) {
        self.update.command(args, reply).await
    }
}

type Radio = LoRa<Sx126x<radio::SubghzSpi<'static>, radio::E5Switch<'static>, Stm32wl>, Delay>;

struct Hello<'a> {
    blink_ms: u32,
    /// None: the radio did not start
    lora: Option<Radio>,
    /// None: the settings' pages of flash could not be used
    store: Option<Store<Part<'a, Flash<'static, Blocking>>>>,
    /// Seals what `++secret` keeps: the key is made from this chip's id
    seal: Seal<ChipRandom>,
}

/// The chip's random number generator, for the nonce of a sealed value
struct ChipRandom(Rng<'static, peripherals::RNG>);

impl Random for ChipRandom {
    async fn fill(&mut self, bytes: &mut [u8]) -> bool {
        // a seed error mends itself and asks to be tried again; a generator without its clock would never answer
        for _ in 0..3 {
            if let Ok(Ok(())) = with_timeout(Duration::from_millis(500), self.0.async_fill_bytes(bytes)).await {
                return true;
            }
        }
        false
    }
}

impl Device for Hello<'_> {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        if let Some(a) = is_cmd(line, "blink") {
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
        } else if let Some(a) = is_cmd(line, "lora") {
            match (a, self.lora.as_mut()) {
                (Some(a), _) if a.len() > 64 => reply.text("error: ++lora TEXT, at most 64 bytes\n"),
                (None, _) => reply.text("error: ++lora TEXT, at most 64 bytes\n"),
                (Some(_), None) => reply.text("error: the radio did not start\n"),
                // the handler waits for the packet to be on the air: a third of a second for 15 bytes
                (Some(a), Some(lora)) => match send(lora, a.as_bytes()).await {
                    Ok(()) => {
                        let _ = writeln!(reply, "sent {} bytes", a.len());
                    }
                    Err(e) => {
                        warn!("lora: {}", e);
                        reply.text("error: the radio did not send\n");
                    }
                },
            }
        } else if let Some(a) = is_cmd(line, "secret") {
            let Some(store) = self.store.as_mut() else {
                reply.text("error: no settings\n");
                return true;
            };
            match a {
                None => match store.get_sealed(&self.seal, "secret").await {
                    Ok(Some(kept)) => {
                        let _ = writeln!(reply, "kept, {} bytes", kept.len());
                    }
                    Ok(None) => reply.text("none\n"),
                    Err(Fault::Seal) => reply.text("error: what is stored does not open in this board\n"),
                    Err(_) => reply.text("error: not read\n"),
                },
                Some(_) if !reply.trusted() => reply.text("error: the secret can only be changed over USB or Bluetooth\n"),
                Some(a) if a.len() > 64 => reply.text("error: ++secret TEXT, at most 64 bytes\n"),
                Some(a) => {
                    let done = match a {
                        "off" => store.remove("secret").await,
                        _ => store.set_sealed(&mut self.seal, "secret", a.as_bytes()).await,
                    };
                    match done {
                        Ok(()) => reply.text("ok\n"),
                        Err(Fault::Random) => reply.text("error: no random numbers to seal with\n"),
                        Err(_) => reply.text("error: not stored\n"),
                    }
                }
            }
        } else {
            return false;
        }
        true
    }
    async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
        reply.text("hello, ");
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++blink [ms] (kept over a restart)  ++lora TEXT (one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm)\n\
         ++secret [TEXT | off] (kept sealed, never shown)\n"
    }
}

const INFO: Info = Info {
    name: "hello",
    title: "Hello",
    what: "Hello on a LoRa-E5 mini, in Rust",
    fw: "fw-rust-stm32wl",
    version: env!("CARGO_PKG_VERSION"),
};

/// The replies to a line, kept until the serial port has time for them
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

#[embassy_executor::main]
async fn main(_spawner: Spawner) {
    // The random number generator runs from the same 4 MHz oscillator as the rest: its usual clock, the PLL, is off
    let mut config = embassy_stm32::Config::default();
    config.rcc.mux.rngsel = embassy_stm32::rcc::mux::Rngsel::MSI;
    let p = embassy_stm32::init(config);
    // The bootloader started the watchdog; from here on it has four seconds
    let dog = RefCell::new(IndependentWatchdog::new(p.IWDG, 4_000_000));
    dog.borrow_mut().unleash();
    let feed = || dog.borrow_mut().pet();

    // Firmware update: the two slots are in the chip's own flash, and checking one reads a hundred kilobytes
    // through SHA-256, which takes seconds at 4 MHz: the watchdog is fed at every piece read
    let flash = RefCell::new(Flash::new_blocking(p.FLASH));
    let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), INFO.fw, INFO.version, TARGET);
    update.start().await;

    // The board's USB serial bridge is on USART1: PB6 sends, PB7 receives
    let (mut tx_buf, mut rx_buf) = ([0u8; 256], [0u8; 256]);
    let mut config = usart::Config::default();
    config.baudrate = 115_200;
    let mut uart = BufferedUart::new(p.USART1, p.PB7, p.PB6, &mut tx_buf, &mut rx_buf, Irqs, config).unwrap();

    // The radio: the module's crystal oscillator is fed from the radio's DIO3, and only the high power output is wired
    let spi = radio::SubghzSpi::new(Spi::new_subghz(p.SUBGHZSPI, p.DMA1_CH1, p.DMA1_CH2, Irqs));
    let switch = radio::E5Switch::new(Output::new(p.PA4, Level::Low, Speed::Low), Output::new(p.PA5, Level::Low, Speed::Low));
    let config = sx126x::Config {
        chip: Stm32wl { use_high_power_pa: true },
        tcxo_ctrl: Some(TcxoCtrlVoltage::Ctrl1V7),
        use_dcdc: true,
        rx_boost: false,
    };
    let lora = match LoRa::new(Sx126x::new(spi, switch, config), false, Delay).await {
        Ok(lora) => Some(lora),
        Err(e) => {
            warn!("no radio: {}", e);
            None
        }
    };

    // Settings: six kilobytes of the same flash, which an update leaves alone
    let mut store = Store::new(Part::new(&flash, LAYOUT.settings, &feed)).ok();
    let blink_ms = match store.as_mut() {
        Some(store) => store.get_u32("blink").await.ok().flatten().unwrap_or(0),
        None => {
            warn!("no settings");
            0
        }
    };

    let board = Board { led: Output::new(p.PB5, Level::High, Speed::Low), update };
    // What ++secret keeps is sealed with a key of this chip's id: a copy of the flash does not show it
    let seal = Seal::new(&embassy_stm32::uid::uid(), "hello secret", ChipRandom(Rng::new(p.RNG, Irqs)));
    let mut craft = Craft::new(INFO, board, Hello { blink_ms, lora, store, seal });
    info!("{}, serial {}, {} {}", craft.name(), craft.serial(), INFO.fw, INFO.version);
    if craft.platform.update.on_trial() {
        info!("on trial: ++fw confirm keeps this program");
    }

    let mut input = Input::<512>::new(true);
    let mut out = Out { buf: [0; 1024], len: 0 };
    let mut bytes = [0u8; 64];
    let mut blink_at = Instant::now();
    loop {
        feed();
        // an installation was asked for, or a trial ran out: the bootloader does the rest
        if craft.platform.update.poll(Instant::now().as_millis() as u32) {
            let _ = uart.flush().await;
            craft.platform.reboot();
        }
        // Twice a second at least, whatever the blink period: the watchdog is fed and the update looked at here
        let idle = Instant::now() + Duration::from_millis(500);
        let wake = if craft.device.blink_ms > 0 { blink_at.min(idle) } else { idle };
        match select(uart.read(&mut bytes), Timer::at(wake)).await {
            Either::First(Ok(n)) => {
                for &c in &bytes[..n] {
                    craft.feed(&mut input, c, &mut out).await;
                }
            }
            Either::First(Err(_)) => {} // a framing error or an overrun: the line is lost, the next one is not
            Either::Second(()) => {}
        }
        if craft.device.blink_ms > 0 && Instant::now() >= blink_at {
            let on = craft.platform.led_state();
            craft.platform.led(!on);
            blink_at = Instant::now() + Duration::from_millis(craft.device.blink_ms as u64);
        }
        if out.len > 0 {
            let _ = uart.write_all(&out.buf[..out.len]).await;
            out.len = 0;
        }
    }
}

async fn send<RK: lora_phy::mod_traits::RadioKind, DLY: embedded_hal_async::delay::DelayNs>(
    lora: &mut LoRa<RK, DLY>,
    data: &[u8],
) -> Result<(), RadioError> {
    let mdltn = lora.create_modulation_params(SpreadingFactor::_10, Bandwidth::_125KHz, CodingRate::_4_5, LORA_HZ)?;
    let mut pkt = lora.create_tx_packet_params(8, false, true, false, &mdltn)?;
    lora.prepare_for_tx(&mdltn, &mut pkt, LORA_DBM, data).await?;
    lora.tx().await
}
