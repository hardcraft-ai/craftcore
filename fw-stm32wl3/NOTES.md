# Notes for an AI: STM32WL33

What to know before wiring something to a NUCLEO-WL33CC1 or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0` to `PB15` (ports A and B). The whole tables, pin by pin, are in
[src/pins_stm32wl33cc.h](src/pins_stm32wl33cc.h).

## Not free on the board

- PA2 and PA3 are the debug port (SWDIO, SWCLK), PA1 and PA15 the serial port, PB4 the LED (LD2, lights low): all
  refused by `craft_pin()`. LD1 is on PA14 and LD3 on PB5, both lighting low.
- Buttons B1 on PA0, B2 on PA11 and B3 on PB15, each low when pressed; give them a pull-up.

## Good to know

- **The UARTs count their baud rate from a fixed 16 MHz**, whatever the core runs at; the timers from 64 MHz, SPI
  from the core's clock.
- **The watchdog keeps its state through a system reset.** One written to before its slow clock was chosen stays
  stuck with its update flags up for good; craftcore resets it through RCC (APB0RSTR.WDGRST) first, which takes two
  ticks of the slow clock to end (RCC CIFR.WDGRSTF says when).
- The slow clock (the watchdog's, the RTC's, the radio's wake-up timer's) is chosen in RCC CFGR.CLKSLOWSEL: nothing at
  reset, craftcore takes the internal LSI (24 to 49 kHz, depending on the chip).
- Edges are kept in SYSCFG, one bit for each pin of both ports: every pin can be watched at once.
- **For probe tools:**
  - The flash starts at 0x10040000 and has 2 kB pages. It is written through its command register at 0x40001000:
    ADDRESS is the word index from the start of the flash, COMMAND 0x11 erases the page of that address, 0x33 writes
    DATA0, 0xCC writes DATA0 to DATA3 (16 bytes, aligned). Bit 0 of IRQRAW says the command is done; write 1 to clear.
  - The ROM at 0x10000000 runs first after a reset and uses the first 64 bytes of the RAM. A program run from RAM
    starts at 0x20000100: the vector table must sit on a 256-byte border.
  - OpenOCD 0.12 has no target for the chip: a plain cortex_m target on the SWD port works, with `reset_config
    sysresetreq`. A `reset halt` stops in the ROM.
  - The 64-bit unique number is at 0x10001EF0.
