// SPDX-License-Identifier: Apache-2.0
//! The Pico W's radio chip (CYW43439), for the LED that hangs on it. It takes its firmware at every start, which is
//! some tenths of a second in which the rest of the program already runs; the LED follows once the chip is up.
use core::future::poll_fn;
use core::task::Poll;

use embassy_futures::join::join;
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

/// What the radio takes of the RP2040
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
pub async fn run(p: Parts, led: impl Fn() -> bool) {
    let mut pio = Pio::new(p.pio, Irqs);
    let spi = radio_spi::RadioSpi::new(
        &mut pio.common,
        pio.sm0,
        2,
        pio.irq0,
        Output::new(p.select, Level::High),
        p.data,
        p.clock,
        dma::Channel::new(p.dma, Irqs),
    );
    let mut state = cyw43::State::new();
    let (_net, mut control, runner) = cyw43::new(
        &mut state,
        Output::new(p.power, Level::Low),
        spi,
        cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0.bin")),
        cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/nvram_rp2040.bin")),
    )
    .await;
    let follow = async {
        control.init(cyw43::aligned_bytes!(concat!(env!("OUT_DIR"), "/43439A0_clm.bin"))).await;
        let mut shown = false;
        loop {
            // no waker is kept: led() wakes the core, and the program's futures are then all looked at
            shown = poll_fn(|_| if led() != shown { Poll::Ready(!shown) } else { Poll::Pending }).await;
            control.gpio_set(0, shown).await;
        }
    };
    join(runner.run(), follow).await;
}
