// SPDX-License-Identifier: Apache-2.0
//! craftcore's firmware update (`++fw`, [`craftcore::fw`]) on [Embassy's bootloader](embassy_boot), for any flash
//! that `embedded-storage` knows.
//!
//! Embassy's bootloader does the hard part: it exchanges two areas of flash page by page, goes on where it was if the
//! power fails in the middle, and brings the previous program back when the new one is not confirmed. This crate is
//! what joins it to craftcore, on both sides of the restart:
//!
//! - a bootloader calls [`prepare`] and starts the program at [`Layout::active`];
//! - the program gives craftcore a [`BootSlots`], which is its [`Slots`].
//!
//! Both read the same [`Layout`], and both share one flash driver in a `RefCell`: nothing here runs in an interrupt.
#![no_std]
#![forbid(unsafe_code)]

use core::cell::RefCell;

use craftcore::fw::{Fault, Slot, Slots, State, BLOCK};
use craftcore::Str;
use embassy_boot::{AlignedBuffer, BlockingFirmwareState, BootLoader, BootLoaderConfig};
use embedded_storage::nor_flash::{ErrorType, NorFlash, NorFlashError, NorFlashErrorKind, ReadNorFlash};

/// A stretch of flash: where it starts, counted from the start of the flash, and its bytes.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Area {
    pub at: u32,
    pub size: u32,
}

/// Where things are in a chip's flash. Every area is a whole number of the flash's erase units.
///
/// The bootloader is at the start of the flash and ends at `state`; its last 16 bytes are its version as text, zero
/// padded.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Layout {
    /// The bootloader's notes: what was asked for, and how far an exchange has come
    pub state: Area,
    /// Neither read nor written by an update: the device's settings (craftcore-store)
    pub settings: Area,
    /// Slot A: the program that runs. Its last erase unit holds the manifest, so a program has that much less
    pub active: Area,
    /// Slot B: one erase unit longer than `active`, which the exchange needs
    pub staging: Area,
}

impl Layout {
    /// Where the bootloader's version is: the 16 bytes before `state`.
    pub const fn boot_version(&self) -> u32 {
        self.state.at - 16
    }
}

/// Layouts by chip.
pub mod layout {
    use super::{Area, Layout};

    /// STM32WLE5JC and its kin with 256 kB of flash in pages of 2 kB: 16 kB for the bootloader, 4 kB of state, 6 kB
    /// of settings, and a program of at most 112 kB.
    pub const STM32WL_256K: Layout = Layout {
        state: Area { at: 0x4000, size: 0x1000 },
        settings: Area { at: 0x5000, size: 0x1800 },
        active: Area { at: 0x6800, size: 0x1_c800 },
        staging: Area { at: 0x2_3000, size: 0x1_d000 },
    };

    /// RP2040 with 2 MB of flash in units of 4 kB, as on a Raspberry Pi Pico: 32 kB for the bootloader (the boot
    /// ROM's second stage in its first 256 bytes), 4 kB of state, 28 kB of settings, and a program of at most
    /// 508 kB. The megabyte after slot B is nobody's.
    pub const RP2040_2M: Layout = Layout {
        state: Area { at: 0x8000, size: 0x1000 },
        settings: Area { at: 0x9000, size: 0x7000 },
        active: Area { at: 0x1_0000, size: 0x8_0000 },
        staging: Area { at: 0x9_0000, size: 0x8_1000 },
    };

    /// RP2350 with 4 MB of flash in units of 4 kB, as on a Raspberry Pi Pico 2: as above, with a program of at most
    /// 1020 kB. What comes after slot B is nobody's.
    pub const RP2350_4M: Layout = Layout {
        state: Area { at: 0x8000, size: 0x1000 },
        settings: Area { at: 0x9000, size: 0x7000 },
        active: Area { at: 0x1_0000, size: 0x10_0000 },
        staging: Area { at: 0x11_0000, size: 0x10_1000 },
    };
}

/// An [`Area`] of a flash that others use too, as a flash of its own.
pub struct Part<'a, F> {
    flash: &'a RefCell<F>,
    area: Area,
    feed: &'a dyn Fn(),
}

impl<'a, F> Part<'a, F> {
    /// `feed` is called before every read, write and erase: for a watchdog.
    pub fn new(flash: &'a RefCell<F>, area: Area, feed: &'a dyn Fn()) -> Self {
        Self { flash, area, feed }
    }

    fn inside(&self, offset: u32, len: usize) -> bool {
        (offset as u64) + (len as u64) <= self.area.size as u64
    }
}

/// What a [`Part`] answers when it cannot do it.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum PartError<E> {
    /// Outside the area
    Outside,
    Flash(E),
}

impl<E: NorFlashError> NorFlashError for PartError<E> {
    fn kind(&self) -> NorFlashErrorKind {
        match self {
            PartError::Outside => NorFlashErrorKind::OutOfBounds,
            PartError::Flash(e) => e.kind(),
        }
    }
}

impl<F: NorFlash> ErrorType for Part<'_, F> {
    type Error = PartError<F::Error>;
}

impl<F: NorFlash> ReadNorFlash for Part<'_, F> {
    const READ_SIZE: usize = F::READ_SIZE;

    fn read(&mut self, offset: u32, bytes: &mut [u8]) -> Result<(), Self::Error> {
        if !self.inside(offset, bytes.len()) {
            return Err(PartError::Outside);
        }
        (self.feed)();
        self.flash.borrow_mut().read(self.area.at + offset, bytes).map_err(PartError::Flash)
    }

    fn capacity(&self) -> usize {
        self.area.size as usize
    }
}

impl<F: NorFlash> NorFlash for Part<'_, F> {
    const WRITE_SIZE: usize = F::WRITE_SIZE;
    const ERASE_SIZE: usize = F::ERASE_SIZE;

    fn erase(&mut self, from: u32, to: u32) -> Result<(), Self::Error> {
        if from > to || to > self.area.size {
            return Err(PartError::Outside);
        }
        // unit by unit: a whole slot at once would be seconds without a word to the watchdog
        let mut at = from;
        while at < to {
            let end = (at + F::ERASE_SIZE as u32).min(to);
            (self.feed)();
            self.flash.borrow_mut().erase(self.area.at + at, self.area.at + end).map_err(PartError::Flash)?;
            at = end;
        }
        Ok(())
    }

    fn write(&mut self, offset: u32, bytes: &[u8]) -> Result<(), Self::Error> {
        if !self.inside(offset, bytes.len()) {
            return Err(PartError::Outside);
        }
        (self.feed)();
        self.flash.borrow_mut().write(self.area.at + offset, bytes).map_err(PartError::Flash)
    }
}

/// For a bootloader, before it starts the program: does what was asked for at the last restart. Exchanges the slots
/// if a new program waits in slot B, changes them back if the new program was started and not confirmed, and goes on
/// with either where a power cut stopped it.
///
/// `PAGE` is the flash's erase unit in bytes. An error is the flash's, and the exchange may be half done: restart
/// and call again.
pub fn prepare<F: NorFlash, const PAGE: usize>(
    flash: &RefCell<F>,
    layout: &Layout,
    feed: &dyn Fn(),
) -> Result<(), Fault> {
    let mut page = AlignedBuffer([0; PAGE]);
    let mut boot = BootLoader::new(BootLoaderConfig {
        active: Part::new(flash, layout.active, feed),
        dfu: Part::new(flash, layout.staging, feed),
        state: Part::new(flash, layout.state, feed),
    });
    boot.prepare_boot(&mut page.0).map(|_| ()).map_err(|_| Fault)
}

/// The two slots of a [`Layout`], for craftcore's [`Update`](craftcore::fw::Update).
///
/// After an exchange the previous program lies in slot B one erase unit further on than an image is received to:
/// that is how Embassy's bootloader keeps the way back open. craftcore then finds no image in slot B (`++fw` says
/// "slot B: empty") until the next one is received, or until the bootloader has changed the slots back.
pub struct BootSlots<'a, F> {
    flash: &'a RefCell<F>,
    layout: Layout,
    feed: &'a dyn Fn(),
}

impl<'a, F: NorFlash> BootSlots<'a, F> {
    pub fn new(flash: &'a RefCell<F>, layout: Layout, feed: &'a dyn Fn()) -> Self {
        Self { flash, layout, feed }
    }

    fn part(&self, area: Area) -> Part<'a, F> {
        Part::new(self.flash, area, self.feed)
    }

    /// The bootloader's notes, read and written the way the bootloader does
    fn notes<R>(&self, f: impl FnOnce(&mut BlockingFirmwareState<'_, Part<'a, F>>) -> R) -> R {
        let mut word = AlignedBuffer([0; 32]);
        f(&mut BlockingFirmwareState::new(self.part(self.layout.state), &mut word.0[..F::WRITE_SIZE.max(F::READ_SIZE)]))
    }

    /// Writes a note. A reset in the middle of an earlier one can leave a word that reads as erased and that an STM32's
    /// flash still refuses to write, before the page is erased: without the second try such a board could never be
    /// updated again. Erased notes alone say that the program in slot A starts, should the power go in between.
    fn note<E>(&self, f: impl Fn(&mut BlockingFirmwareState<'_, Part<'a, F>>) -> Result<(), E>) -> Result<(), Fault> {
        if self.notes(&f).is_ok() {
            return Ok(());
        }
        self.part(self.layout.state).erase(0, self.layout.state.size).map_err(|_| Fault)?;
        self.notes(&f).map_err(|_| Fault)
    }
}

impl<F: NorFlash> Slots for BootSlots<'_, F> {
    fn room(&self) -> u32 {
        self.layout.active.size - F::ERASE_SIZE as u32
    }

    fn boot(&mut self) -> Str<16> {
        let (mut b, mut s) = ([0; 16], Str::new());
        if self.flash.borrow_mut().read(self.layout.boot_version(), &mut b).is_ok() {
            let b = &b[..b.iter().position(|&c| c == 0).unwrap_or(16)];
            // blank flash, or anything else that is not text, is no bootloader
            if let Ok(text) = core::str::from_utf8(b) {
                let _ = core::fmt::Write::write_str(&mut s, text);
            }
        }
        s
    }

    async fn state(&mut self) -> Result<State, Fault> {
        match self.notes(|n| n.get_state()) {
            Ok(embassy_boot::State::Swap) => Ok(State::Trial),
            Ok(embassy_boot::State::Revert) => Ok(State::Reverted),
            Ok(_) => Ok(State::Normal),
            Err(_) => Err(Fault),
        }
    }

    async fn read(&mut self, slot: Slot, offset: u32, buf: &mut [u8]) -> Result<(), Fault> {
        let area = if slot == Slot::A { self.layout.active } else { self.layout.staging };
        self.part(area).read(offset, buf).map_err(|_| Fault)
    }

    async fn write(&mut self, offset: u32, block: &[u8; BLOCK]) -> Result<(), Fault> {
        let mut part = self.part(self.layout.staging);
        if offset % F::ERASE_SIZE as u32 == 0 {
            part.erase(offset, offset + F::ERASE_SIZE as u32).map_err(|_| Fault)?;
        }
        part.write(offset, block).map_err(|_| Fault)
    }

    async fn install(&mut self) -> Result<(), Fault> {
        self.note(|n| n.mark_updated())
    }

    async fn confirm(&mut self) -> Result<(), Fault> {
        self.note(|n| n.mark_booted())
    }
}
