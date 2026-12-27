# Notes for an AI: nRF52832, nRF52840 and nRF5340

What to know before wiring something to these chips or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `P0.13`, `P1.02`.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, SPI, PWM, UART | any pin: every part of the chip can be led to any pin |
| `craft_adc` | nRF52: P0.02 to P0.05, P0.28 to P0.31. nRF5340: P0.04 to P0.07, P0.25 to P0.28 |
| `craft_pwm` | four pins at a time, all of one frequency, from 4 Hz |
| `craft_uart_open` | one, on an nRF52840 and nRF5340. An nRF52832 has a single UART and the line protocol has it |
| `craft_spi_open` | one set of pins by the chip's own part, up to 8 MHz; a second set goes by the pins, slower |

Not to be had: P0.00 and P0.01 (the 32 kHz crystal), the reset pin (P0.21 on the nRF52 DK, P0.18 on an nRF52840), the
LED, and the serial port's pins on the DKs.

## Good to know

- **The ADC takes the pin from its output driver.** A pin that is driven high and then measured reads whatever is left
  on it, sinking as you look. Measure pins that something else drives. Pull-ups stay on and read right.
- **A watched pin is an input.** The edge interrupt overrides the pin's direction, so a pin cannot be driven and have
  its edges counted at once.
- Eight pins can be watched at a time.
- The nRF52 DK's supply is 3.0 V, not 3.3 V. The ADC's full scale is 3.6 V, whatever the supply.
- P0.09 and P0.10 are the NFC antenna's pins on an nRF52 until the chip is told otherwise.
- With Bluetooth on (the SoftDevice), the radio comes first: an interrupt may be held up by a few hundred microseconds,
  so nothing that counts single microseconds in software is exact. TIMER0 is the SoftDevice's; the HAL uses TIMER1.
- The nRF5340's network core has the radio; the HAL runs on the application core.
- The reset pin of an nRF5340 and an nRF52832 takes the RAM's contents, everywhere (measured with the pin low for 50 ms;
  on the nRF52832 5 ms was enough): what `.noinit` holds is kept over a software reset
  and the watchdog only. An nRF52840 keeps it over the pin too.
- The SPI of an nRF52832 sends byte by byte here, not by DMA: its DMA part has an error with single bytes.
- Tried on an nRF52 DK: pins, edges, timers, ADC, PWM, and the SPI with its output led to its input. The HAL's
  parts are only built for the nRF52840 and the nRF5340. On an nRF5340 DK: a pin's pulls, and what the suites try (examples/hello-nrf52).
