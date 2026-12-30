// SPDX-License-Identifier: Apache-2.0
//! A Pico W's and a Pico 2 W's radio chip (CYW43439): Wi-Fi, and the board's LED, which hangs on it. It takes its firmware at every start, which is
//! some tenths of a second in which the rest of the program already runs; the LED follows once the chip is up.
use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;

use embassy_futures::join::join;
use embassy_net::StackResources;
use embassy_rp::clocks::RoscRng;
use embassy_rp::gpio::{Level, Output};
use embassy_rp::peripherals::{DMA_CH0, PIN_23, PIN_24, PIN_25, PIN_29, PIO0};
use embassy_rp::pio::{self, Pio};
use embassy_rp::{bind_interrupts, dma, Peri};

#[path = "../../hello-pico-w/src/radio_spi.rs"]
mod radio_spi;

bind_interrupts!(struct Irqs {
    PIO0_IRQ_0 => pio::InterruptHandler<PIO0>;
    DMA_IRQ_0 => dma::InterruptHandler<DMA_CH0>;
});

/// DHCP, names, the line protocol's two, the console page's three, `++id`'s and mDNS, and four for the program
const SOCKETS: usize = 13;

/// What the system clock is divided by for the radio's bus: 31 MHz of 125, and 25 MHz of an RP2350's 150. With 2 there
/// too the bus is too fast for a Pico 2 W, as Embassy's own examples have found
const DIVIDER: u8 = if cfg!(feature = "rp2350") { 3 } else { 2 };

/// What the radio takes of the chip
pub struct Parts {
    pub pio: Peri<'static, PIO0>,
    pub dma: Peri<'static, DMA_CH0>,
    pub power: Peri<'static, PIN_23>,
    pub data: Peri<'static, PIN_24>,
    pub select: Peri<'static, PIN_25>,
    pub clock: Peri<'static, PIN_29>,
}

/// Starts the radio and keeps its LED as `led` has it. A chip that does not answer keeps this waiting, and the rest
/// of the program goes on without its LED; one that answers wrong ends in a panic, and the next start tries again.
///
/// To be called once: what the network keeps is in statics of its own. `name` is the board's on the network, `id` the
/// answer to who is there.
pub async fn run(p: Parts, name: &str, id: &str, led: impl Fn() -> bool) {
    static mut RADIO: MaybeUninit<cyw43::State> = MaybeUninit::uninit();
    static mut NET: MaybeUninit<StackResources<SOCKETS>> = MaybeUninit::uninit();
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
    let (device, mut control, runner) = cyw43::new(
        radio,
        Output::new(p.power, Level::Low),
        spi,
        cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0.bin")),
        cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/nvram_rp2040.bin")),
    )
    .await;
    // DHCP asks again after 2 s, not 10: the first DISCOVER after a join is lost now and then (one start in ten on
    // the board tried), and the address then came 11 s after the join
    let mut dhcp = embassy_net::DhcpConfig::default();
    dhcp.retry_config.discover_timeout /= 5;
    dhcp.retry_config.initial_request_timeout /= 2;
    let online = async {
        control.init(cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_clm.bin"))).await;
        // Powered from USB: the radio stays awake, for answers without delay
        control.set_power_management(cyw43::PowerManagementMode::None).await;
        let (stack, mut stack_runner) =
            embassy_net::new(device, embassy_net::Config::dhcpv4(dhcp), resources, RoscRng.next_u64());
        join(stack_runner.run(), crate::net::run(control, stack, name, id, led)).await;
    };
    join(runner.run(), online).await;
}
