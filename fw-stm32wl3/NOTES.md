# Notes for an AI: STM32WL33

What to know before wiring something to a NUCLEO-WL33CC1 or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0` to `PB15` (ports A and B). The whole tables, pin by pin, are in
[src/pins_stm32wl33cc.h](src/pins_stm32wl33cc.h).

## Not free on the board

- PA2 and PA3 are the debug port (SWDIO, SWCLK), PA1 and PA15 the serial port, PB4 the LED (LD2, lights low): all
  refused by `craft_pin()`. LD1 is on PA14 and LD3 on PB5, both lighting low.
- Buttons B1 on PA0, B2 on PA11 and B3 on PB15, each low when pressed; give them a pull-up. Each has a capacitor:
  a pin read right after its pull was changed still shows the old level for some milliseconds.

## Good to know

- **The ROM starts the program with interrupts masked** (PRIMASK set): craftcore unmasks them at the start. A start-up
  file of your own that does not will see no interrupt at all.
- **After reset the pulls come from the PWR block, not from GPIOx_PUPDR** (PWR_CR1.APC is set, and the ports start
  with pull-ups on every pin). craftcore clears APC, so that `CRAFT_PIN_UP` and `CRAFT_PIN_DOWN` work.
- The ROM copies the reset flags of RCC_CSR to RAM at 0x20000010 and clears the register: read the reason for the
  last reset there (bit 30 a lockup, bit 29 the watchdog, bit 28 software, bit 27 power-on, bit 26 the reset pin). `++last`
  does.

- **The UARTs count their baud rate from a fixed 16 MHz**, whatever the core runs at; the timers from 64 MHz, SPI
  from the core's clock.
- **The watchdog keeps its state through a system reset.** One written to before its slow clock was chosen stays
  stuck with its update flags up for good; craftcore resets it through RCC (APB0RSTR.WDGRST) first, which takes two
  ticks of the slow clock to end (RCC CIFR.WDGRSTF says when).
- The slow clock (the watchdog's, the RTC's, the radio's wake-up timer's) is chosen in RCC CFGR.CLKSLOWSEL: nothing at
  reset, craftcore takes the internal LSI (24 to 49 kHz, depending on the chip).
- **The ADC is not ST's usual one.** Eight pins reach it as single inputs, VINP0..3 (PB3, PB1, PA3, PB5) and
  VINM0..3 (PB2, PB0, PA2, PB4), in pairs for differential ones; each input has its range (1.2, 2.4 or 3.6 V)
  against the chip's own reference, not against VDD. craftcore uses 3.6 V for all and turns the code into
  millivolts with ST's gain and offset words for the chip (0x10001E00 to 0x10001E20). A conversion goes through
  the averager (16 samples to 16 bits), so the ADC runs continuously until the result is in and is then stopped.
- The ADC sees a pin only in analog mode: a pin driven as an output reads nothing useful. In analog mode the GPIO
  pulls are off, but the PWR block's pulls (PWR_PUCRx/PDCRx with CR1.APC) still act: that is how the inputs were
  tested without wires.
- The temperature sensor is on the 1.2 V range: tenths of a degree = the 12-bit code - C30 (0x10001E60) + the
  temperature of that point (0x10001E5C, 300 = 30 C).
- The radio (MR_SUBG) needs the 48 MHz crystal (RCC CR.HSEON) and the 64 MHz oscillator locked to it
  (CR.HSIPLLON), and runs its digital part at 16 MHz (the crystal / 3). The crystal's load is trimmed in
  RCC RFSWHSECR (SWXOTUNE 32, GMC 40, as ST's board files set it).
- The SMPS feeds the power amplifier and must be told the board's inductor: PWR CR5.SMPSBOMSEL = 2 for 10 uH with
  4.7 uF, as on the Nucleo. The chip comes up with 1.
- Only the high-power output (TX_HP) is wired on the Nucleo: PA_CONFIG drive mode 2, up to 16 dBm. The power is set
  as eight ramp steps in PA_LEVEL_3_0/7_4, the top one used, in half-dB steps under 0x51 (16 dBm).
- The synthesizer: SYNTH_FREQ = B * f / 48 MHz as 8.20 fixed point, B = 4 for 826 to 958 MHz, 8 for 413 to 479 and
  12 for 276 to 318 (BS = 1 and bit 6 of the radio's register at +0x10C, which the device header does not name).
- TX and RX are started with ST's sequence around the command: the command register first set to NOP with
  BACK2ACTIVE, 0x87 written to the radio's register at +0xC0, the command, a few cycles, then 0x07 there.
- RSSI in dBm = the register / 2 - 160 (RX_INDICATOR, RUN and ON_SYNC).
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
- On Linux, ModemManager probes a new serial port with AT commands, and the ST-LINK/V3 then takes no more data
  towards the board until it is plugged in again (writes time out; what the board sends still arrives). Tell
  ModemManager to leave ST's devices alone: a udev rule `ATTRS{idVendor}=="0483", ENV{ID_MM_DEVICE_IGNORE}="1"`.
