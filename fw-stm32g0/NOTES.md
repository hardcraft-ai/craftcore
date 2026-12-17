# Notes for an AI: STM32G071

What to know before wiring something to a NUCLEO-G071RB or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0` to `PF1` (ports A, B, C, D and F). The whole tables, pin by pin,
are in [src/pins_stm32g071rb.h](src/pins_stm32g071rb.h).

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | every pin the package has, but the ones below |
| `craft_adc` | PA0 to PA7, PB0 to PB2, PB10 to PB12, PC4, PC5 |
| `craft_pwm` | PA0 to PA11, PA15, PB0, PB1, PB3 to PB11, PB13 to PB15, PC1, PC2, PC4 to PC12, PD0 to PD4, PF0, PF1. Seven timers, each with one frequency for all its pins |
| `craft_uart_open`, three at most | TX and RX of the same part: PA9 and PA10, or PB6 and PB7 (UART1); PB10 and PB11, PB8 and PB9, or PC4 and PC5 (UART3); PA0 and PA1, or PC10 and PC11 (UART4) |
| `craft_spi_open`, the chip's own part | clock, out, in: PB3, PB5, PB4; PB13, PB15, PB14. Any other pins work too, slower |

The chip's own SPI runs at 64 MHz divided by 2, 4, 8 and so on to 256: 32 MHz at the most, and the next one below what
was asked.

## Not free on the board

- PA5 (green LED), PA2 and PA3 (the serial port), PA13 and PA14 (the debug port) are refused by `craft_pin()`. With PA5
  the Arduino header's SPI clock (D13) is the LED's pin too.
- PC13: the blue button, low when pressed; the board pulls it up. The black one is the reset.
- PC14 and PC15 go to the clock crystal.

## Good to know

- The RAM is 36 kB: loaded modules get what `MODULES_RAM` gives them, 4 to 16 kB.
- **Edges share sixteen lines**, one for the pins of the same number: PA3 and PB3 cannot be watched at once.
- **PA8, PB15, PD0 and PD2 start with pull-downs of some 5 kilohms**, meant for a USB-C socket. craftcore takes them off
  at the start; a program of your own that does not will wonder why a pull-up does nothing there.
- UART3 and 4 have no FIFO and do not go below 977 baud.
- **While the ADC reads a pin, its pull does nothing.** A pin with nothing on it reads what it likes.
- The ADC measures against the supply, and the supply once, at the first reading, against the chip's own reference.
- A PWM pin whose timer already runs at another frequency is refused when the pin has no other timer; craftcore looks
  for a free one first.
- **For probe tools:** the identity is at 0x40015800. The flash is written 8 bytes at a time, each once between erases of
  its 2 kB page. The chip looks once, when it gets its power, whether its flash is empty, and starts its ROM's
  bootloader at every reset after that: a program written into an empty chip runs only when the flag for it (bit 16 of
  FLASH_ACR) is cleared, or the power has been off.
- **The ST-LINK/V2-1's serial port stops for good after a piece of exactly 16, 32, 48 … bytes, or of some 300 and more**
  sent in one go (seen with its firmware V2J31M21), until the board is plugged in again. The board itself runs on. The
  console, the IDE and tools/mod/insmod.py send such text in smaller pieces with a short pause between
  (`writing()` in console/probes.js); a terminal program of your own that goes quiet after a long line has met this.
- A charge-only or poor USB cable lights the board but leaves it off the USB: try another cable before looking further.
