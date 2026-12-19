// SPDX-License-Identifier: Apache-2.0
//! hello on a Seeed LoRa-E5 mini (STM32WLE5JC), in Rust: craftcore's line protocol on the board's USB serial port
//! (115200 baud), and two commands of its own:
//!
//!   ++blink [ms]     blink the red LED every ms milliseconds; 0 stops
//!   ++lora TEXT      send TEXT as one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm
//!
//! Any other line is answered with "hello, " and the line. The watchdog runs from the start.
#![no_std]
#![no_main]

mod radio;

use core::fmt::Write as _;

use craftcore::{is_cmd, Craft, Device, Info, Input, Platform, Reply, Sink, Str};
use defmt::{info, warn};
use embassy_executor::Spawner;
use embassy_futures::select::{select, Either};
use embassy_stm32::gpio::{Level, Output, Speed};
use embassy_stm32::spi::Spi;
use embassy_stm32::usart::{self, BufferedUart};
use embassy_stm32::wdg::IndependentWatchdog;
use embassy_stm32::{bind_interrupts, dma, peripherals};
use embassy_time::{Delay, Duration, Instant, Timer};
use embedded_io_async::{Read, Write};
use lora_phy::mod_params::{Bandwidth, CodingRate, RadioError, SpreadingFactor};
use lora_phy::sx126x::{self, Stm32wl, Sx126x, TcxoCtrlVoltage};
use lora_phy::LoRa;
use {defmt_rtt as _, panic_probe as _};

bind_interrupts!(struct Irqs {
    USART1 => usart::BufferedInterruptHandler<peripherals::USART1>;
    SUBGHZ_RADIO => radio::RadioIrq;
    DMA1_CHANNEL1 => dma::InterruptHandler<peripherals::DMA1_CH1>;
    DMA1_CHANNEL2 => dma::InterruptHandler<peripherals::DMA1_CH2>;
});

const LORA_HZ: u32 = 868_100_000;
const LORA_DBM: i32 = 14;

struct Board {
    /// The red LED, D5 on PB5: lit when the pin is low
    led: Output<'static>,
}

impl Platform for Board {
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
    fn fw(&mut self, _args: Option<&str>, reply: &mut Reply) {
        let _ = writeln!(reply, "{} {} (lora-e5-mini), no update bootloader: install through the debug port", INFO.fw, INFO.version);
    }
}

#[derive(Default)]
struct Hello {
    blink_ms: u32,
    /// A packet asked for with ++lora: sent by the main loop, which can wait for the radio
    send: Option<Str<64>>,
}

impl Device for Hello {
    fn command(&mut self, line: &str, reply: &mut Reply) -> bool {
        if let Some(a) = is_cmd(line, "blink") {
            match a {
                Some(a) => self.blink_ms = craftcore::atoi(a).max(0) as u32,
                None => reply.int(self.blink_ms as i32),
            }
        } else if let Some(a) = is_cmd(line, "lora") {
            match a {
                Some(a) if a.len() <= 64 => {
                    let mut text = Str::new();
                    let _ = text.write_str(a);
                    self.send = Some(text);
                }
                _ => reply.text("error: ++lora TEXT, at most 64 bytes\n"),
            }
        } else {
            return false;
        }
        true
    }
    fn line(&mut self, data: &[u8], reply: &mut Reply) {
        reply.text("hello, ");
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++blink [ms]  ++lora TEXT (one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm)\n"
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
    let p = embassy_stm32::init(Default::default());
    let mut dog = IndependentWatchdog::new(p.IWDG, 4_000_000);
    dog.unleash();

    // The board's USB serial bridge is on USART1: PB6 sends, PB7 receives
    let (mut tx_buf, mut rx_buf) = ([0u8; 256], [0u8; 256]);
    let mut config = usart::Config::default();
    config.baudrate = 115_200;
    let mut uart = BufferedUart::new(p.USART1, p.PB7, p.PB6, &mut tx_buf, &mut rx_buf, Irqs, config).unwrap();

    let board = Board { led: Output::new(p.PB5, Level::High, Speed::Low) };
    let mut craft = Craft::new(INFO, board, Hello::default());
    info!("{}, serial {}", craft.name(), craft.serial());

    // The radio: the module's crystal oscillator is fed from the radio's DIO3, and only the high power output is wired
    let spi = radio::SubghzSpi::new(Spi::new_subghz(p.SUBGHZSPI, p.DMA1_CH1, p.DMA1_CH2, Irqs));
    let switch = radio::E5Switch::new(Output::new(p.PA4, Level::Low, Speed::Low), Output::new(p.PA5, Level::Low, Speed::Low));
    let config = sx126x::Config {
        chip: Stm32wl { use_high_power_pa: true },
        tcxo_ctrl: Some(TcxoCtrlVoltage::Ctrl1V7),
        use_dcdc: true,
        rx_boost: false,
    };
    let mut lora = match LoRa::new(Sx126x::new(spi, switch, config), false, Delay).await {
        Ok(lora) => Some(lora),
        Err(e) => {
            warn!("no radio: {}", e);
            None
        }
    };

    let mut input = Input::<512>::new(true);
    let mut out = Out { buf: [0; 1024], len: 0 };
    let mut bytes = [0u8; 64];
    let mut blink_at = Instant::now();
    loop {
        dog.pet();
        let blink = craft.device.blink_ms;
        let wake = if blink > 0 { blink_at } else { Instant::now() + Duration::from_millis(500) };
        match select(uart.read(&mut bytes), Timer::at(wake)).await {
            Either::First(Ok(n)) => {
                for &c in &bytes[..n] {
                    craft.feed(&mut input, c, &mut out);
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
        if let Some(text) = craft.device.send.take() {
            let res = match lora.as_mut() {
                Some(lora) => send(lora, text.as_bytes()).await,
                None => Err(RadioError::Reset),
            };
            match res {
                Ok(()) => {
                    let _ = writeln!(Text(&mut out), "sent {} bytes", text.as_bytes().len());
                }
                Err(e) => {
                    warn!("lora: {}", e);
                    out.out(b"error: the radio did not send\n");
                }
            }
        }
        if out.len > 0 {
            let _ = uart.write_all(&out.buf[..out.len]).await;
            out.len = 0;
        }
    }
}

struct Text<'a>(&'a mut Out);

impl core::fmt::Write for Text<'_> {
    fn write_str(&mut self, s: &str) -> core::fmt::Result {
        self.0.out(s.as_bytes());
        Ok(())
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
