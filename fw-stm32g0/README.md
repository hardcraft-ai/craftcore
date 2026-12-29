# fw-stm32g0

craftcore for ST's STM32G071, as on the NUCLEO-G071RB.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (115200 baud, 8N1). On the board that is the serial port of its own debugger, the
  ST-LINK/V2-1: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring
  from the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's own 96-bit number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in four seconds.
  `++last` says what started the chip (the watchdog, a software reset, power on, the reset pin); after a fault, the
  address of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang` stops the
  program on purpose, `++hang fault` in a fault (over the serial port only).
- A log of events that outlives restarts, power cuts and a new program: `++log` ([below](#the-log-of-events)).
- The pins, edges, a timer, I2C, SPI, UART, ADC and PWM of [common/hal.h](../common/hal.h), and
  [modules](../tools/mod) loaded into the running program.
- **Install on a Nucleo** in the console writes hello and connects to it.
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section writes the
  `.bin` at the start of the flash, or the `.hex`: in the browser's list the board is *STM32 STLink*. The board's drive
  (`NODE_G071RB`) takes the `.bin` too.

The core and its parts run at 64 MHz from a PLL on the chip's own oscillator; no crystal is needed.

## The log of events

`++log` lists what happened to the device, the newest 20 entries; `++log 40` everything from entry 40 on, `++log clear`
empties it (over the serial port only):

```
log: in flash, next 45, 4 lines
41  up 0 s  start: the watchdog
42  up 0 s  start: a fault at 0x08000b54, lr 0x08000a31
43  up 0 s  the same start 12 more times
44  up 3712 s  wifi lost 0 0
```

Every start is an entry with its cause, a new version of the program is one, and a device adds its own with
`craft_log()` ([common/log.h](../common/log.h)): events and up to two numbers, never what a user typed. Call it
from the main loop, not from an interrupt. A start like the one before it is only counted, so that a device that keeps restarting neither wears the
flash nor pushes the rest out; the count can be short by up to half after a power cut.

Where the log is (`CRAFT_LOG`):

| | Keeps over | Costs |
| --- | --- | --- |
| `flash` | restarts, power cuts, a new program | the last 4 kB of flash (two pages, 254 entries), 3.4 kB of program |
| `ram` | restarts, not power cuts | the newest 8 entries in 164 bytes of RAM, 2.2 kB of program |
| `off` | | nothing: `++log` says there is none |

For `ram` the chip's RAM must keep its contents over a reset. Some STM32s clear a part of it, as their option bytes
say, so a board of another chip gets no log until that has been seen on it. Writing an entry holds the core for
some 0.2 ms, and starting a new page, once in 127 entries, for 22 ms: bytes that come to a UART meanwhile can be lost.
A programmer that erases the whole chip takes the log too.

## Building

```sh
cmake -S examples/hello-stm32g0 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32g0/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_g071rb` | its name in `++fw`; another name is a board of your own: say the rest |
| `CRAFT_CHIP` | `stm32g071rb` | the only one so far |
| `CRAFT_LED` | `PA5` | the LED's pin, `PA5-` for one that lights low, empty for none |
| `CRAFT_BUTTON` | `PC13-` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_LOG` | `flash` | where the log of events is: `flash`, `ram` or `off` |
| `CRAFT_UART` | `PA2,PA3` | TX and RX pins, on one UART |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by
[fw-stm32h5/tools/pins.py](../fw-stm32h5/tools/pins.py).

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM, to try a change without writing the flash
([common/ramrun.cmake](../common/ramrun.cmake); the IDE's **Run in RAM** does all of it). It has 27 kB for itself there.

To write the program with OpenOCD: `sh fw-stm32g0/tools/flash.sh build/hello.bin [PROBE]`, PROBE the ST-LINK's serial
number when more than one is plugged in.

## Tests

[examples/hello-stm32g0/tests](../examples/hello-stm32g0/tests) has the TestCraft suites for hello on the board:
`health.tc`, `provision.tc` (a board put into use) and `endurance.tc` (nightly); see [testing](../testing/README.md).
Their results are under [Tested](#tested).

## Tested

On a NUCLEO-G071RB, through its own ST-LINK with the console's code in Node: hello written to flash (10 kB in 0.5 s), the
whole 128 kB read in 1 s and written back in 2.5 s, again with only the changed pages, pieces across page borders and at
the end of the flash, a chip that takes its flash for empty, and a program run from RAM; built by the browser's
compiler too, for flash and for RAM. hello's commands over the serial port, the LED; inputs with pull-ups and
pull-downs, PA8 and PB15 included, edges, the timer, PWM from 50 Hz to 100 kHz, the ADC following the chip's
own DAC (four points from 0.33 to 2.5 V), UARTs 1, 3 and 4 looped back inside the chip at 1200 to
4 000 000 baud, SPI looped back to 32 MHz and its four modes, a module loaded and taken out, the watchdog restarting
a core left in a loop and one stopped by a fault.

With the suites (0.1.1, through an ST-LINK on another computer reached with ssh), written with [tools/flash.sh](tools/flash.sh):
`provision.tc` 4 of 4; `health.tc` 7 of 7, the reset pin pulled by the ST-LINK among them; of `endurance.tc`, 100 restarts
(answering again in 0.12 s), 5 faults on purpose each with the address of its instruction in `++last`, a hung program
started again by the watchdog 5 times out of 5, 3.88 to 3.89 s after `++hang`, and 5000 lines of 48 bytes back whole
(slowest 83 ms); an hour asked every ten seconds without a missing answer or a restart. `++last` said power on after the
USB cable was pulled and put back, and the reset pin after the black button.

With the log of events (0.1.2): the same suites but for the hour, and `log.tc`: each kind of start, repeated starts, 600
events through the two pages, and ten times the reset pin pulled while events were written, after which no entry was
false and the log went on. The log stayed over installing a program twice. The RAM log too kept over `++rst`, the watchdog, a fault and the
reset pin on this chip. Not tried: the supply cut in the middle of a write.

Not tested: **Install on a Nucleo** with this board, the button being pressed, I2C and SPI with a device, the low-power
modes.
