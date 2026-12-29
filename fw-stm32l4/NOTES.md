# Notes for an AI: STM32L432

What to know before wiring something to an STM32L432 or writing a driver. The API is [common/hal.h](../common/hal.h); pins
are named `PA0` to `PH3`. The whole tables, pin by pin, are in [src/pins_stm32l432k.h](src/pins_stm32l432k.h).

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | every pin the 32-pin package has, but the ones below |
| `craft_adc` | PA0 to PA7, PB0, PB1 |
| `craft_pwm` | PA0 to PA3, PA5 to PA10, PA15, PB0, PB1, PB3, PB6. Four timers, each with one frequency for all its pins |
| `craft_uart_open`, two at most | TX and RX of the same part: PA9 and PA10, or PB6 and PB7 (UART1); PA2 and PA3, or PA2 and PA15 (UART2) |
| `craft_spi_open`, the chip's own part | clock, out, in: PA5 or PA1, PA7, PA6; PB3, PB5, PB4. Any other pins work too, slower |

PA11 and PA12 (USB), PA13 and PA14 (the debug port) and the LED's pin are refused by `craft_pin()`.

## Good to know

- **PH3 is BOOT0**: high at a reset, it starts the ROM's bootloader instead of the program, unless the option bytes say
  otherwise. PC14 and PC15 go to the clock crystal on a board that has one.
- **Edges share sixteen lines**, one for the pins of the same number: PA3 and PB3 cannot be watched at once.
- The UARTs do not go below 1221 baud.
- The chip's own SPI runs at 80 MHz divided by 2, 4, 8 and so on to 256: the next one below what was asked.
- **While the ADC reads a pin, its pull does nothing.** Each reading measures the supply first, so it stays right on a
  battery that empties. An ADC that only stands ready takes hundreds of microamps: craftcore turns it off after each reading.
- **For a battery's voltage** put a divider behind a switch (a transistor on a pin) and close it only while measuring: pin
  high, some milliseconds, `craft_adc()`, pin low.
- **Asleep the debug port and the USB port are gone.** Keep a device that sleeps awake for some seconds after its start, or only
  its reset pin reaches it. A computer plugged in later is not noticed by itself: watch a pin that sees the USB supply.
- **A sleep of more than 2.5 s costs some milliseconds awake** for slowing the watchdog down and back; a shorter one some 20 µs.
- **The time asleep** is the chip's own oscillator's without a crystal: counted against the core's clock at the first sleep,
  within some percent. With `CRAFT_LSE=ON` it is the crystal's.
- In Standby the pins float, pulls included: what must be held needs a resistor on the board.
- **The USB pins stay off until the chip is told that their supply is there** (USV in PWR_CR2).
- **For probe tools:** the identity is at 0xE0042000. The flash is written 8 bytes at a time, each once between erases of
  its 2 kB page. The core's caches keep what they read from the flash before a write: they are emptied after it.
- **A program that sleeps deeply can leave the debug port dead** (no answer, or only now and then while it is awake).
  `tools/flash.sh` then attaches with the reset pin held low and stops the core at its first instruction; the J-Link
  needs the reset pin wired for that.
