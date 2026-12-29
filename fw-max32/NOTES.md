# Notes for an AI: MAX32657

What to know before wiring something to a MAX32657EVKIT or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `P0.0` to `P0.13`.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | P0.0 to P0.4, P0.6 to P0.8, P0.10 to P0.12 |
| `craft_adc` | none: the chip has no ADC |
| `craft_pwm` | P0.1; P0.2 or P0.7; P0.3 or P0.6; P0.4. Each has a frequency of its own; of a pair only one at a time |
| `craft_uart_open` | none: the chip's only UART is the line protocol's |
| `craft_spi_open`, the chip's own part | clock P0.6, out P0.2, in P0.4, up to 6.25 MHz. Any other pins work too, slower |

Not to be had: P0.5 and P0.9 (the serial port), P0.13 (the LED).

## Good to know

- With so few pins, plan them first: the SPI takes three that also have PWM.
- On the kit the accelerometer (ADXL367) is on I2C at 0x53, behind jumpers; P0.12 is the button SW2. P0.4 read low
  on the kit tried, even when driven high: look at what is on it before using it.
- **A timer's output shows on its pin only while the OUTEN bit is 0.** The name says the opposite.
- The SPI's clock divider counts half the peripherals' clock (12.5 MHz).
- A write to a timer's counter or compare register takes effect later: wait for WRDONE before the next one.
- The flash is written in lines of 16 bytes, each once between erases, and blank flash does not read as 0xFF
  throughout. See [README](README.md), "The flash and its error correction".
- There is no second serial port, so a UART module (a radar, a GPS) does not go on this chip.
- Tried on a MAX32657EVKIT: pins, edges, timers, PWM, I2C with its accelerometer. The SPI clocks and sends at the right
  speed; receiving waits for a device.
- **The chip has no register for why it started**, but the watchdog's control register keeps a flag of its restart
  (RST_LATE) until it is cleared; RST_EARLY beside it reads as one always. RAM keeps its contents over every restart but a
  loss of the supply, so a word there tells power on, and another `++rst`. What is left is the reset pin, or a debugger's
  reset, which looks the same; so would a dip of the supply too short for the RAM to notice.
- **The UART's framing error comes after its byte**: RX_FERR is still 0 when the byte is in the FIFO, and reads as 1 about
  a bit later, when the next one may be there already. After a line held low (a J-Link's port opened for the first time) a
  0x00 comes, then the flag, then a 0xFF; craftcore takes neither.
