# Notes for an AI: SAM E51 and PIC32CM MC

What to know before wiring something to one of these Curiosity Nano boards or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0` to `PB31`. The whole tables, pin by pin, are in
[src/pins_same51j20a.h](src/pins_same51j20a.h) and [src/pins_pic32cm1216mc00032.h](src/pins_pic32cm1216mc00032.h).

## Which pins do what: SAM E51

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | every pin the package has, but the ones below |
| `craft_adc` | PA2 to PA11, PB0 to PB9 |
| `craft_pwm` | PA8 to PA24, PB2, PB10 to PB15, PB30, PB31. Five timers (TCC0 to TCC4), each with one frequency for all its pins |
| `craft_uart_open`, two at most | TX on pad 0 of a SERCOM, RX on another pad of the same: PA4 and PA5, PA12 and PA13, PB8 and PB9 |
| `craft_spi_open`, the chip's own part | out on pad 0 and clock on pad 1 (or out on pad 3), in on a pad left over: out PA4, clock PA5, in PA6. Up to 12 MHz. Any other pins work too, slower |

Not to be had on the board: PA14 (the LED), PB16 and PB17 (the serial port), PA30 and PA31 (the debug port). PA15 is its
button, low when pressed; it wants the pull-up.

## Which pins do what: PIC32CM MC

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | PA2 to PA11, PA14 to PA19, PA24, PA25, PA27, PA28: this chip has port A only |
| `craft_adc` | PA2 to PA11 |
| `craft_pwm` | PA4 to PA11, PA14 to PA19, PA24, PA25. Three timers (TCC0 to TCC2), each with one frequency for all its pins |
| `craft_uart_open`, two at most | TX on pad 0 or 2 of a SERCOM, RX on another pad of the same: PA4 and PA5, PA8 and PA9, PA16 and PA17 |
| `craft_spi_open`, the chip's own part | out PA4, clock PA5, in PA6, or as the table allows. Up to 12 MHz. Any other pins work too, slower |

Not to be had on the board: PA23 (the LED, lit when low), PA0 and PA1 (the serial port), PA30 and PA31 (the debug port).
PA22 is its button. The RAM is 16 kB: loaded modules get a few kB of it (`MODULES_RAM`), and a program run from RAM must
fit in 12 kB.

## Good to know

- **Edges share sixteen lines**, one for the pins of the same number modulo 16: PA5, PA21 and PB5 cannot be watched at
  once. PA8 cannot be watched at all. On a PIC32CM MC a few pins differ: the second column of its table.
- **A pin a UART or SPI has is pulled low** by its pull resistor, whatever was asked. An RX or MISO that must rest high
  when nothing drives it needs a resistor of its own.
- **While the ADC reads a pin, its pull does nothing.** A pin with nothing on it reads what it likes: some 0.8 V
  on the SAM E51 tried, 2 V on the PIC32CM.
- The ADC measures against the supply, and the supply once, at the first reading, against the chip's own 1 V reference.
- A watched pin is an input; its level still reads.
- A PWM pin whose timer already runs at another frequency is refused when both its timers are taken; craftcore looks
  for a free one first.
- The register for an output's level also chooses the direction of a pull. Code that uses the registers itself has to
  set it again when a pin turns from one to the other.
- **The debugger moves the serial line when its port is opened**, which reads as a broken byte: craftcore drops bytes
  with a framing error.
- **For probe tools: never read 0xE0042000 on a SAM E51** (where an STM32 keeps its identity). The core's own registers
  stop answering until the reset pin is pulled, while the program runs on. The identity is at 0x41002018.
- The nEDBG clears the debug port's errors only with the CMSIS-DAP command WriteABORT, not with a transfer to ABORT,
  and reads RDBUFF itself after an access port read: read again, it is 0 on the PIC32CM.
- **The nEDBG cuts the chip's supply on request**, itself staying on: a text file on its USB drive that says `CMD:0V`, then
  one with `CMD:3V3` (debugger firmware 1.16 or newer; nothing happens to a board fed from elsewhere). `tools/power.sh`
  does it, from Linux only: macOS 15 hung on the drive for ten minutes when twenty cuts followed one another, and
  everything that ran `lsof` with it. The drive takes these commands on both boards, though their KIT-INFO.TXT says there is no drag and drop.
- OpenOCD 0.12.0 on Linux ended in a buffer overflow of its own when it opened an nEDBG; `tools/nedbg.mjs` does not need it.
