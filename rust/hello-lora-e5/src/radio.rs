// SPDX-License-Identifier: Apache-2.0
//! The sub-GHz radio inside an STM32WL, as lora-phy wants it: the SPI device (its select line is a bit of a PWR
//! register), reset, busy, the interrupt, and the antenna switch of the LoRa-E5 module (PA4 and PA5).

use embassy_stm32::gpio::Output;
use embassy_stm32::interrupt::InterruptExt;
use embassy_stm32::mode::Async;
use embassy_stm32::spi::mode::Master;
use embassy_stm32::spi::Spi;
use embassy_stm32::{interrupt, pac};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::signal::Signal;
use embassy_time::Timer;
use embedded_hal_async::delay::DelayNs;
use embedded_hal_async::spi::{ErrorType, Operation, SpiDevice};
use lora_phy::mod_params::RadioError;
use lora_phy::mod_traits::InterfaceVariant;

static IRQ: Signal<CriticalSectionRawMutex, ()> = Signal::new();

/// The radio's interrupt stays up until the driver has read why: the handler turns it off, and `await_irq` on again.
pub struct RadioIrq;

impl interrupt::typelevel::Handler<interrupt::typelevel::SUBGHZ_RADIO> for RadioIrq {
    unsafe fn on_interrupt() {
        interrupt::SUBGHZ_RADIO.disable();
        IRQ.signal(());
    }
}

pub struct SubghzSpi<'d> {
    spi: Spi<'d, Async, Master>,
}

impl<'d> SubghzSpi<'d> {
    pub fn new(spi: Spi<'d, Async, Master>) -> Self {
        Self { spi }
    }
}

impl ErrorType for SubghzSpi<'_> {
    type Error = embassy_stm32::spi::Error;
}

impl SpiDevice for SubghzSpi<'_> {
    async fn transaction(&mut self, ops: &mut [Operation<'_, u8>]) -> Result<(), Self::Error> {
        pac::PWR.subghzspicr().modify(|w| w.set_nss(false));
        let mut res = Ok(());
        for op in ops {
            res = match op {
                Operation::Read(b) => self.spi.read(b).await,
                Operation::Write(b) => self.spi.write(b).await,
                Operation::Transfer(r, w) => self.spi.transfer(r, w).await,
                Operation::TransferInPlace(b) => self.spi.transfer_in_place(b).await,
                Operation::DelayNs(ns) => {
                    Timer::after_nanos(*ns as u64).await;
                    Ok(())
                }
            };
            if res.is_err() {
                break;
            }
        }
        pac::PWR.subghzspicr().modify(|w| w.set_nss(true));
        res
    }
}

/// The LoRa-E5 module's antenna switch.
pub struct E5Switch<'d> {
    /// PA4: high to receive
    rx: Output<'d>,
    /// PA5: high to transmit (through the high power output, the only one the module has wired)
    tx: Output<'d>,
}

impl<'d> E5Switch<'d> {
    pub fn new(rx: Output<'d>, tx: Output<'d>) -> Self {
        Self { rx, tx }
    }
}

impl InterfaceVariant for E5Switch<'_> {
    async fn reset(&mut self, delay: &mut impl DelayNs) -> Result<(), RadioError> {
        pac::RCC.csr().modify(|w| w.set_rfrst(true));
        delay.delay_ms(1).await;
        pac::RCC.csr().modify(|w| w.set_rfrst(false));
        delay.delay_ms(1).await;
        Ok(())
    }

    async fn wait_on_busy(&mut self) -> Result<(), RadioError> {
        while pac::PWR.sr2().read().rfbusys() {}
        Ok(())
    }

    async fn await_irq(&mut self) -> Result<(), RadioError> {
        unsafe { interrupt::SUBGHZ_RADIO.enable() };
        IRQ.wait().await;
        Ok(())
    }

    async fn enable_rf_switch_rx(&mut self) -> Result<(), RadioError> {
        self.tx.set_low();
        self.rx.set_high();
        Ok(())
    }

    async fn enable_rf_switch_tx(&mut self) -> Result<(), RadioError> {
        self.rx.set_low();
        self.tx.set_high();
        Ok(())
    }

    async fn disable_rf_switch(&mut self) -> Result<(), RadioError> {
        self.rx.set_low();
        self.tx.set_low();
        Ok(())
    }
}
