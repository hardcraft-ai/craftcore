// SPDX-License-Identifier: Apache-2.0
//! The update bootloader for an STM32WL with 256 kB of flash, such as the STM32WLE5JC of a LoRa-E5.
//!
//! At every start it does what was asked for at the last one (craftcore-boot's `prepare`, which is Embassy's
//! bootloader): exchanges the two slots when a new program waits, or changes them back when the new program was not
//! confirmed. Then it starts the program. The watchdog runs from here on, eight seconds at first; the exchange feeds
//! it page by page, and a power cut or a reset in the middle is picked up at the next start.
#![no_std]
#![no_main]

use core::cell::RefCell;

use cortex_m_rt::entry;
use craftcore_boot::layout::STM32WL_256K as LAYOUT;
use embassy_stm32::flash::{Flash, FLASH_BASE};
use embassy_stm32::wdg::IndependentWatchdog;

/// The last 16 bytes of the bootloader's flash: its version, which `++fw` shows as "boot 0.1.0"
#[link_section = ".boot_version"]
#[used]
static VERSION: [u8; 16] = {
    let (text, mut b, mut i) = (env!("CARGO_PKG_VERSION").as_bytes(), [0; 16], 0);
    while i < text.len() && i < 15 {
        b[i] = text[i];
        i += 1;
    }
    b
};

const RAM: core::ops::RangeInclusive<u32> = 0x2000_0000..=0x2001_0000;

#[entry]
fn main() -> ! {
    let p = embassy_stm32::init(Default::default());
    let wdg = RefCell::new(IndependentWatchdog::new(p.IWDG, 8_000_000));
    wdg.borrow_mut().unleash();
    let feed = || wdg.borrow_mut().pet();
    let flash = RefCell::new(Flash::new_blocking(p.FLASH));

    if craftcore_boot::prepare::<_, 2048>(&flash, &LAYOUT, &feed).is_err() {
        // the flash did not take something: from the start again, the exchange goes on where it was
        cortex_m::peripheral::SCB::sys_reset();
    }
    // A program starts with its stack pointer, which points into RAM. Blank flash, or anything else: stay here,
    // where a debug probe finds the chip quiet
    let mut word = [0; 4];
    let _ = flash.borrow_mut().blocking_read(LAYOUT.active.at, &mut word);
    if !RAM.contains(&u32::from_le_bytes(word)) {
        loop {
            feed();
        }
    }
    feed();
    let program = FLASH_BASE as u32 + LAYOUT.active.at;
    // SAFETY: slot A holds a program (its first word is a stack pointer), and nothing of the bootloader runs after
    // this: the vector table is the program's from here on, and `bootload` takes its stack and its reset handler
    unsafe {
        cortex_m::Peripherals::steal().SCB.vtor.write(program);
        cortex_m::asm::bootload(program as *const u32)
    }
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    cortex_m::peripheral::SCB::sys_reset()
}
