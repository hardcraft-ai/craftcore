# Notes for an AI: CC2652R

What to know before wiring something to a CC26x2R LaunchPad or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `DIO0` to `DIO30`.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, SPI, PWM, UART | any pin: every part of the chip can be led to any pin |
| `craft_adc` | DIO23 to DIO30 |
| `craft_pwm` | six pins, each with a frequency of its own, from 3 Hz |
| `craft_uart_open` | one (UART1); the line protocol has the other |
| `craft_spi_open` | one set of pins by the chip's own part, up to 12 MHz; a second set goes by the pins, slower |

Not to be had: DIO2 and DIO3 (the serial port), DIO7 (the LED).

## Good to know

- On the LaunchPad DIO6 is the red LED, DIO13 and DIO14 the buttons, and DIO8, DIO9, DIO10 and DIO20 go to the flash
  chip on the board: other pins are easier.
- The ADC measures against the chip's own 4.3 V, so it reads up to the supply (at most 3.8 V), with the factory's
  corrections. It samples for 170 µs, so a source of some tens of kilohms is fine.
- A soft-float module file (built for a Cortex-M0) is refused here: this build passes floats in registers. Files built
  for a CC2652 load on a MAX32657 and the other way round.
- After a restart from the debug port the chip waits for the debugger: see [README](README.md), "Restarts and the
  debugger".
- Tried on a LaunchPad: pins, edges, timers, ADC, PWM, and the UART and SPI through the parts' own loopback (115200 and
  9600 baud; 250 kHz, 1 and 12 MHz).

## What a restart leaves

Measured on a CC2652R, by writing patterns and restarting it both ways (`++rst`, and the watchdog):

- **Every restart clears the RAM**, all 80 kB of it, and the always-on part's clock compare and battery limit registers.
  `.noinit` in the RAM would keep nothing.
- **The 4 kB beside the sensor controller (0x400E0000) stay.** After power on they hold anything. `.noinit` is linked
  there: the last fault's address, the log and the mark of a restart without a reset. A program for the sensor
  controller needs that RAM, and `.noinit` a place at its end then.
- `AON_PMCTL:RESETCTL.RESET_SRC` tells the last reset's source: the pin 1, a software reset (`SYSRESET`) 6, and the
  watchdog 7 (`WARMRESET`).
- OpenOCD 0.12 reaches the chip through the XDS110 and halts it, but its polling powers JTAG again right after the reset
  pin, and the boot ROM then waits for the debugger. `tools/xds110.mjs` lets go after the pin.
