// SPDX-License-Identifier: Apache-2.0
//! A Pico W's and a Pico 2 W's radio chip (CYW43439): Wi-Fi, and the board's LED, which hangs on it. It takes its firmware at every start, which is
//! some tenths of a second in which the rest of the program already runs; the LED follows once the chip is up.
use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;

use cyw43::{JoinError, JoinOptions};

use embassy_futures::join::join;
use embassy_net::StackResources;
use embassy_rp::clocks::RoscRng;
use embassy_rp::gpio::{Level, Output};
use embassy_rp::peripherals::{DMA_CH0, PIN_23, PIN_24, PIN_25, PIN_29, PIO0};
use embassy_rp::pio::{self, Pio};
use embassy_rp::{bind_interrupts, dma, Peri};

use crate::wifi::Link;

#[path = "../../hello-pico-w/src/radio_spi.rs"]
mod radio_spi;
#[cfg(feature = "ble")]
#[path = "radio_ble.rs"]
mod radio_ble;

bind_interrupts!(struct Irqs {
    PIO0_IRQ_0 => pio::InterruptHandler<PIO0>;
    DMA_IRQ_0 => dma::InterruptHandler<DMA_CH0>;
});

/// What the system clock is divided by for the radio's bus: 31 MHz of 125, and 25 MHz of an RP2350's 150. With 2 there
/// too the bus is too fast for a Pico 2 W, as Embassy's own examples have found
const DIVIDER: u8 = if cfg!(feature = "rp2350") { 3 } else { 2 };

impl crate::wifi::Radio for cyw43::Control<'_> {
    async fn join(&mut self, name: &str, password: &str) -> Result<(), Link> {
        let options = if password.is_empty() { JoinOptions::new_open() } else { JoinOptions::new(password.as_bytes()) };
        cyw43::Control::join(self, name, options).await.map_err(|e| match e {
            JoinError::NetworkNotFound => Link::NotFound,
            JoinError::AuthenticationFailure => Link::WrongPassword,
            JoinError::JoinFailure(status) => Link::Failed(status),
        })?;
        // the radio passes multicast frames up only for addresses it is told: mDNS's group
        let _ = self.add_multicast_address([0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb]).await;
        Ok(())
    }
    async fn leave(&mut self) {
        cyw43::Control::leave(self).await;
    }
    async fn led(&mut self, on: bool) {
        self.gpio_set(0, on).await;
    }
}

/// What the radio takes of the chip
pub struct Parts {
    pub pio: Peri<'static, PIO0>,
    pub dma: Peri<'static, DMA_CH0>,
    pub power: Peri<'static, PIN_23>,
    pub data: Peri<'static, PIN_24>,
    pub select: Peri<'static, PIN_25>,
    pub clock: Peri<'static, PIN_29>,
}

/// The board on Bluetooth: its name, that with the end of the board's id, and the chip's id
#[cfg(feature = "ble")]
pub struct Air<'a> {
    pub title: &'a str,
    pub full: &'a str,
    pub uid: [u8; 6],
}

/// Starts the radio and keeps its LED as `led` has it. A chip that does not answer keeps this waiting, and the rest
/// of the program goes on without its LED; one that answers wrong ends in a panic, and the next start tries again.
///
/// To be called once: what the network keeps is in statics of its own. `name` is the board's on the network, `id` the
/// answer to who is there.
pub async fn run(p: Parts, name: &str, id: &str, #[cfg(feature = "ble")] air: Air<'_>, led: impl Fn() -> bool) {
    static mut RADIO: MaybeUninit<cyw43::State> = MaybeUninit::uninit();
    static mut NET: MaybeUninit<StackResources<{ crate::net::SOCKETS }>> = MaybeUninit::uninit();
    // SAFETY: the one call of this function has them to itself
    let (radio, resources) = unsafe {
        ((*addr_of_mut!(RADIO)).write(cyw43::State::new()), (*addr_of_mut!(NET)).write(StackResources::new()))
    };
    let mut pio = Pio::new(p.pio, Irqs);
    let spi = radio_spi::RadioSpi::new(
        &mut pio.common,
        pio.sm0,
        DIVIDER,
        pio.irq0,
        Output::new(p.select, Level::High),
        p.data,
        p.clock,
        dma::Channel::new(p.dma, Irqs),
    );
    let power = Output::new(p.power, Level::Low);
    let firmware = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0.bin"));
    let nvram = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/nvram_rp2040.bin"));
    #[cfg(not(feature = "ble"))]
    let (device, mut control, runner) = cyw43::new(radio, power, spi, firmware, nvram).await;
    #[cfg(feature = "ble")]
    let (device, bluetooth, mut control, runner) = {
        let bluetooth = cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_btfw.bin"));
        cyw43::new_with_bluetooth(radio, power, spi, firmware, bluetooth, nvram).await
    };
    let online = async {
        control.init(cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_clm.bin"))).await;
        // Powered from USB: the radio stays awake, for answers without delay
        control.set_power_management(cyw43::PowerManagementMode::None).await;
        let (stack, mut stack_runner) =
            embassy_net::new(device, crate::net::dhcp(name), resources, RoscRng.next_u64());
        join(stack_runner.run(), crate::wifi::run(control, stack, name, id, led)).await;
    };
    #[cfg(feature = "ble")]
    let online = {
        let hci = radio_ble::Hci(bluetooth);
        join(online, async move {
            let Some(server) = crate::ble::server(air.full) else { return };
            loop {
                crate::ble::switched(true).await;
                crate::ble::set_state(crate::ble::State::Starting);
                crate::ble::run(&hci, &server, air.uid, name, air.title, air.full).await;
            }
        })
    };
    join(runner.run(), online).await;
}
