// SPDX-License-Identifier: Apache-2.0
//! A pin of the board by its name, used the same way on every chip: each chip's own file says how it is done there.
use crate::chip::{pin_is_output, pin_mode, pin_number, pin_read, pin_write};
use embassy_time::Timer;

/// What holds a pin when nothing else does.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Pull {
    None,
    Up,
    Down,
}

/// A pin of the board, an input until it is told to be an output. It lets go of its wire when it is dropped;
/// `core::mem::forget` leaves it as it is.
pub struct Pin {
    n: u8,
    out: bool,
    pull: Pull,
}

/// A free pin by its name on the chip, such as [`A_PIN`](crate::A_PIN). One that was left as an output still is.
pub fn pin(name: &str) -> Option<Pin> {
    let n = pin_number(name)?;
    let out = pin_is_output(n);
    if !out {
        pin_mode(n, false, Pull::None);
    }
    Some(Pin { n, out, pull: Pull::None })
}

impl Pin {
    pub fn set_as_output(&mut self) {
        self.out = true;
        pin_mode(self.n, true, self.pull);
    }
    pub fn set_as_input(&mut self) {
        self.out = false;
        pin_mode(self.n, false, self.pull);
    }
    pub fn set_pull(&mut self, pull: Pull) {
        self.pull = pull;
        pin_mode(self.n, self.out, pull);
    }
    /// The level it drives, before it is an output too: one that starts high never dips.
    pub fn set_level(&mut self, high: bool) {
        pin_write(self.n, high);
    }
    pub fn set_high(&mut self) {
        self.set_level(true);
    }
    pub fn set_low(&mut self) {
        self.set_level(false);
    }
    /// What the wire is at, whoever drives it.
    pub fn is_high(&self) -> bool {
        pin_read(self.n)
    }
    pub fn is_low(&self) -> bool {
        !self.is_high()
    }
    pub fn toggle(&mut self) {
        self.set_level(!self.is_high());
    }
    /// Until the wire is high; it is looked at every millisecond.
    pub async fn wait_for_high(&mut self) {
        while self.is_low() {
            Timer::after_millis(1).await;
        }
    }
    pub async fn wait_for_low(&mut self) {
        while self.is_high() {
            Timer::after_millis(1).await;
        }
    }
}

impl Drop for Pin {
    fn drop(&mut self) {
        pin_mode(self.n, false, Pull::None);
    }
}
