// SPDX-License-Identifier: Apache-2.0
//! The update bootloader for an RP2040 with 2 MB of flash, such as a Raspberry Pi Pico, or an RP2350 with 4 MB, such as
//! a Pico 2.
//!
//! At every start it does what was asked for at the last one (craftcore-boot's `prepare`, which is Embassy's
//! bootloader): exchanges the two slots when a new program waits, or changes them back when the new program was not
//! confirmed. Then it starts the program. The watchdog runs from here on, eight seconds at first; the exchange feeds
//! it unit by unit, and a power cut or a reset in the middle is picked up at the next start. With no program in
//! slot A it goes to the boot ROM's USB drive (BOOTSEL).
#![no_std]
#![no_main]

use core::cell::RefCell;

use cortex_m_rt::entry;
#[cfg(feature = "rp2040")]
use craftcore_boot::layout::RP2040_2M as LAYOUT;
#[cfg(feature = "rp2350")]
use craftcore_boot::layout::RP2350_4M as LAYOUT;
use embassy_rp::flash::{Blocking, Flash};
use embassy_rp::rom_data;
use embassy_rp::watchdog::Watchdog;
use embassy_time::Duration;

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

const FLASH_BASE: u32 = 0x1000_0000;
const FLASH_SIZE: usize = if cfg!(feature = "rp2350") { 4 } else { 2 } * 1024 * 1024;
const RAM: core::ops::RangeInclusive<u32> = 0x2000_0000..=if cfg!(feature = "rp2350") { 0x2008_2000 } else { 0x2004_2000 };
const DOG: Duration = Duration::from_secs(8);
/// Marks the count of starts that `rescue` keeps in the watchdog's first scratch register
#[cfg(feature = "rescue")]
const RESCUE_MARK: u32 = 0xc4af_7000;

/// Into the boot ROM's USB drive, both of its interfaces on and no LED for its activity
fn bootsel() -> ! {
    rom_data::reset_to_usb_boot(0, 0);
    loop {
        cortex_m::asm::nop();
    }
}

#[entry]
fn main() -> ! {
    let p = embassy_rp::init(Default::default());
    let wdg = RefCell::new(Watchdog::new(p.WATCHDOG));
    #[cfg(feature = "rescue")]
    {
        let mut wdg = wdg.borrow_mut();
        let starts = match wdg.get_scratch(0) {
            n if n & !0xff == RESCUE_MARK => n & 0xff,
            _ => 0,
        };
        if starts >= 2 {
            wdg.set_scratch(0, 0);
            bootsel();
        }
        wdg.set_scratch(0, RESCUE_MARK | (starts + 1));
    }
    wdg.borrow_mut().start(DOG);
    let feed = || wdg.borrow_mut().feed(DOG);
    let flash = RefCell::new(Flash::<_, Blocking, FLASH_SIZE>::new_blocking(p.FLASH));

    if craftcore_boot::prepare::<_, 4096>(&flash, &LAYOUT, &feed).is_err() {
        // the flash did not take something: from the start again, the exchange goes on where it was
        cortex_m::peripheral::SCB::sys_reset();
    }
    // A program starts with its stack pointer, which points into RAM. Blank flash, or anything else: the boot ROM's
    // drive, where a program can be put
    let mut word = [0; 4];
    let _ = flash.borrow_mut().blocking_read(LAYOUT.active.at, &mut word);
    if !RAM.contains(&u32::from_le_bytes(word)) {
        bootsel();
    }
    feed();
    let program = FLASH_BASE + LAYOUT.active.at;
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
