// SPDX-License-Identifier: Apache-2.0
//! A Hardcraft device in a few lines of Rust. The program says what its device answers, and what it does meanwhile;
//! this crate has the rest: craftcore's line protocol on the board's own USB port, the update bootloader's side, the
//! watchdog, and the board's LED, button, temperature and pins by the same names on every board.
//!
//! ```ignore
//! #![no_std]
//! #![no_main]
//! use craft::*;
//!
//! struct Hello;
//! impl Device for Hello {
//!     async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
//!         reply.text("hello, ");
//!         reply.out(data);
//!         reply.text("\n");
//!     }
//! }
//!
//! async fn app() {
//!     loop {
//!         led(!led_state());
//!         Timer::after_millis(500).await;
//!     }
//! }
//!
//! craft::main!("hello", Hello, app());
//! ```
//!
//! `app` and the device's answers take turns at their `await`s: a program that computes for long without one, or
//! waits in a loop, stops the USB port too, and the watchdog restarts the board after four to eight seconds. A program that
//! cannot get going (three restarts within ten seconds of their start) leaves the board in BOOTSEL, ready for the
//! next one, so that nobody needs to reach its button.
//!
//! The chip itself is there as well: `craft::embassy_rp`, `embassy_nrf` or `embassy_stm32`, and on a chip that none of
//! them knows of its registers, with `craft::reg`.
#![no_std]
#![allow(async_fn_in_trait)]

#[cfg_attr(feature = "rp", path = "rp.rs")]
#[cfg_attr(feature = "nrf", path = "nrf.rs")]
#[cfg_attr(feature = "stm32", path = "stm32.rs")]
#[cfg_attr(feature = "bare", path = "bare.rs")]
#[cfg_attr(feature = "esp", path = "esp.rs")]
mod chip;
mod link;
mod pins;
#[cfg(feature = "uart")]
mod uart;
#[cfg(feature = "usb")]
mod usb;
#[cfg(feature = "wifi")]
#[cfg_attr(feature = "esp", path = "esp_radio.rs")]
mod radio;
#[cfg(feature = "eth")]
mod eth;
#[cfg(feature = "net")]
mod net;
#[cfg(feature = "ble")]
mod ble;
#[cfg(feature = "wifi")]
mod wifi;

pub use core::cell::{Cell, RefCell};
pub use core::fmt::Write;
pub use core::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, Ordering::Relaxed};

pub use craftcore::{atoi, is_cmd, Device, Info, Reply, Sink, Str};
pub use embassy_futures::join::{join, join3, join4};
pub use embassy_futures::select::{select, select3, Either, Either3};
#[cfg(feature = "nrf")]
pub use embassy_nrf;
#[cfg(feature = "rp")]
pub use embassy_rp;
#[cfg(feature = "stm32")]
pub use embassy_stm32;
#[cfg(feature = "esp")]
pub use esp_hal;
pub use embassy_time::{with_timeout, Duration, Instant, Ticker, Timer};

pub use chip::*;
pub use pins::{pin, Pin, Pull};

#[cfg(feature = "net")]
pub use embassy_net;
#[cfg(feature = "net")]
pub use net::{ip, net};

/// Milliseconds since the start.
pub fn ms() -> u32 {
    Instant::now().as_millis() as u32
}

/// The program's start: its name (lower case, for `++id`), the device, and what runs beside it.
///
/// `main!("hello", Hello, app())`, or without the last when there is nothing to do meanwhile.
#[macro_export]
macro_rules! main {
    ($name:literal, $device:expr $(,)?) => {
        $crate::main!($name, $device, async {});
    };
    ($name:literal, $device:expr, $app:expr $(,)?) => {
        #[unsafe(export_name = "main")]
        pub extern "C" fn __craft_main() -> ! {
            const VERSION: &str = match option_env!("CRAFT_VERSION") {
                Some(v) => v,
                None => "0.1.0",
            };
            $crate::start($name, VERSION, $device, $app)
        }
    };
}

/// A panic: the program starts again. The browser's builds have none of its texts, and stop at a fault instead.
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    chip::crashed()
}

#[cfg(not(feature = "esp"))]
#[cortex_m_rt::exception]
unsafe fn HardFault(_: &cortex_m_rt::ExceptionFrame) -> ! {
    chip::crashed()
}
