# Notes for an AI: EFR32MG22, EFR32MG24 and SiMG301

What to know before wiring something to these chips or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA4`, `PC0` and so on.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, SPI, PWM | any pin |
| `craft_adc` | any pin |
| `craft_pwm` | three pins at a time, all of one frequency |
| `craft_uart_open` | one, on any pin (EFR32MG24, SiMG301), or on PA and PB only (EFR32MG22); the line protocol has another |
| `craft_spi_open` | one set of pins by the chip's own part, up to 10 MHz (EFR32MG22, EFR32MG24) or 19 MHz (SiMG301); a second set goes by the pins, slower, and so do on a SiMG301 pins other than PC and PD |

Not to be had: PA1 and PA2 (the debug port), and the serial port's and the LED's pins as the board sets them, nor a
pin the board wants high (`CRAFT_HIGH`: PB0 on the xG24 Pro Kit).

## Good to know

- `craft_pin()` says no for pins the package does not have: a SiMG301M104LIL has PB0 to PB3 only, for one.
- Not every part of these chips reaches every port, and one led to a port it does not reach says nothing: the UART stays
  silent, the SPI waits for ever. craftcore refuses such pins or does without the part.
- Edges: twelve interrupts, four for each group of pin numbers (0 to 3, 4 to 7, 8 to 11) over all ports. A fifth pin
  of one group is refused.
- EFR32MG22 and EFR32MG24: the ADC measures against the chip's own reference up to 2.4 V, and a higher voltage against
  the supply. A result needs the factory's offset as well as its gain: without the offset, 0 V read 377 mV. Writing
  the ADC's enable while it is still being switched off is a bus fault: wait for DISABLING first.
- EFR32MG22 and EFR32MG24: the USARTs run from the core's clock (20 MHz), the EUSARTs, timers and ADC from the
  19 MHz HFRCO. The oscillators are the chip's own: the PWM read 1 to 2 % low on the board tried.
- A program that another one started (from RAM, or after a bootloader) may find the core on another oscillator: the
  start chooses the FSRCO itself.
- xG24 Pro Kit: BTN0 is PB1 and BTN1 PB3, low when pressed; the board pulls PC4 up and holds PB5 low.
- SiMG301: the ADC's scan table and settings are taken only while the part is off; written while on, the old ones stay
  without a word. Its gain of 0.3125 is some 10 % off as the chip leaves reset (the trim is behind the security core),
  so a pin is measured against the supply, and the supply against the chip's own reference, with a gain of a half.
- SiMG301: the flash is encrypted and the program runs from RAM by default. See [README](README.md), "SiMG301: what is
  different", before writing to the flash.
- SiMG301: the reset pin clears the RAM, a restart by the core or the watchdog does not. What must outlive every restart but
  power on goes into the backup RAM (`BURAM->RET[n].REG`, 32 words): word 31 is the serial port's speed, word 30 the
  log's count of repeated starts.
- SiMG301: a place of the flash for data that was read before it was written is read again from the caches: flush the
  second level's range and invalidate the first (`forget()` in `src/log.c`).
- The settings of an EUSART, too, are taken only while it is off.
- An EUSART's "transmission complete" (STATUS TXC) is down until something has been sent: waiting for it right after a
  start waits for ever.
- EFR32MG22 and EFR32MG24: the program writes its flash through the MSC, whose bus clock is off after a reset. The flash is
  read through the cache, which must be flushed after a write (`src/log.c`).
- Tried on a SiMG301: pins, timers, ADC, PWM, and the UART and SPI through the parts' own loopback (115200 and 9600
  baud; 250 kHz to 12 MHz). Tried on an
  EFR32MG24: the same (SPI 250 kHz to 10 MHz, UART to 1 Mbaud, I2C only with nothing answering). Tried on an
  EFR32BG22C224 with the EFR32MG22's program: the same, each part on pins of every port.
