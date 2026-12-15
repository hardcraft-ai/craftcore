# Notes for an AI: EFR32MG22 and SiMG301

What to know before wiring something to these chips or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA4`, `PC0` and so on.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, SPI, PWM, UART | any pin: every part of the chip can be led to any pin |
| `craft_adc` | any pin |
| `craft_pwm` | three pins at a time, all of one frequency |
| `craft_uart_open` | one; the line protocol has another |
| `craft_spi_open` | one set of pins by the chip's own part, up to 9.5 MHz (EFR32MG22) or 19 MHz (SiMG301); a second set goes by the pins, slower |

Not to be had: PA1 and PA2 (the debug port), and the serial port's and the LED's pins as the board sets them.

## Good to know

- `craft_pin()` says no for pins the package does not have: a SiMG301M104LIL has PB0 to PB3 only, for one.
- Edges: twelve interrupts, four for each group of pin numbers (0 to 3, 4 to 7, 8 to 11) over all ports. A fifth pin
  of one group is refused.
- EFR32MG22: the ADC measures up to 2.42 V with the factory's gain. A higher voltage reads as 2420: use a divider.
- SiMG301: the ADC's scan table and settings are taken only while the part is off; written while on, the old ones stay
  without a word. Its gain of 0.3125 is some 10 % off as the chip leaves reset (the trim is behind the security core),
  so a pin is measured against the supply, and the supply against the chip's own reference, with a gain of a half.
- SiMG301: the flash is encrypted and the program runs from RAM by default. See [README](README.md), "SiMG301: what is
  different", before writing to the flash.
- The settings of an EUSART, too, are taken only while it is off.
- Tried on a SiMG301: pins, timers, ADC, PWM, and the UART and SPI through the parts' own loopback (115200 and 9600
  baud; 250 kHz to 12 MHz). The EFR32MG22 is built only.
