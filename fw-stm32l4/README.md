# fw-stm32l4

craftcore for ST's STM32L432 (KB and KC), a low-power Cortex-M4F with USB of its own.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on the chip's own USB serial port (PA11 and PA12; no crystal needed: the USB clock follows the host's).
- The name and serial number (`++id`) from the chip's own 96-bit number, which is the USB serial number too; `++ver`,
  `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in four seconds. `++last` says what started
  the chip (the watchdog, a software reset, power on, the reset pin); after a fault, the address of the instruction too
  (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang` stops the program on purpose, `++hang fault`
  in a fault (over USB only).
- A log of events that outlives restarts, power cuts and a new program: `++log`, in the last 4 kB of the flash (or in RAM,
  or none: `CRAFT_LOG`), as [fw-stm32g0 has it](../fw-stm32g0/README.md#the-log-of-events).
- `++dfu`: a restart into the chip's USB DFU bootloader in ROM, which takes the next program.
- The pins, edges, a timer, I2C, SPI, UART, ADC and PWM of [common/hal.h](../common/hal.h), and
  [modules](../tools/mod) loaded into the running program.
- `l4_supply()` and `l4_temperature()` (stm32l4.h): the chip's supply in millivolts and its temperature in tenths of a degree.
  The ADC is off between readings.
- Sleep ([common/sleep.h](../common/sleep.h)): `craft_sleep(ms)` in Stop 2 with the RAM kept, ended by the time or an edge of
  a watched pin; `craft_sleep_deep(ms)` in Standby, after which the program starts anew and `craft_woke()` tells it. With a
  computer on the USB port the first stays awake instead. A deep sleep's end is no entry in the log.

The core and its parts run at 80 MHz from a PLL on the chip's own oscillator.

## Building

```sh
cmake -S examples/hello-stm32l4 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32l4/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `stm32l432` | the board's name in `++fw` and `++id` |
| `CRAFT_CHIP` | `stm32l432kb` | or `stm32l432kc`, with 256 kB of flash |
| `CRAFT_LED` | none | the LED's pin, `PA5`, or `PA5-` for one that lights low |
| `CRAFT_LOG` | `flash` | where the log of events is: `flash`, `ram` or `off` |
| `CRAFT_LSE` | `OFF` | `ON`: a 32.768 kHz crystal on PC14 and PC15 keeps the time asleep |

The build fetches Arm's CMSIS core headers, ST's device headers for the family and TinyUSB, each checked against its
SHA-256; see NOTICE. With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM
([common/ramrun.cmake](../common/ramrun.cmake)); it has 48 kB for itself there.

To write a program with a J-Link: `sh fw-stm32l4/tools/flash.sh build/hello.bin PROBE`, PROBE the J-Link's serial number.
Only the pages that change are erased. `tools/reset.sh PROBE core|pin` starts the chip again.

## Tested

On one board with an STM32L432KC, a battery and a USB socket, its debug port on a J-Link and both plugged into another
computer reached with ssh, with the suites in [examples/hello-stm32l4/tests](../examples/hello-stm32l4/tests) (0.1.0):

- `provision.tc` 4 of 4, `health.tc` 8 of 8 (the pulls, the LED, the supply and the temperature, the reset pin and the
  debugger's reset each named by `++last`), `log.tc` 13 of 13, ten times the reset pin pulled while events were
  written among them, after which no entry was false.
- `endurance.tc` 47 of 47: 20 restarts (answering again in 0.9 to 1.1 s, the USB port gone and back), 20 pulls of the reset
  pin, 5 faults on purpose each with the address of its instruction in `++last`, 5 hangs (the watchdog starts the chip
  again 3.8 to 3.9 s after the command), 5000 lines of 48 bytes back whole (median 0.7 ms, slowest 19 ms), and an hour
  asked every ten seconds without a missing answer or a restart.
- The J-Link attached under reset to a program that slept with the debug port off, and wrote hello over it.
- The battery and the USB cable taken out and put back: `++last` says power on, and the log kept its entries and went on.
- I2C to a display (an SSD1306 on PB7 and PB6), its driver a module loaded into [examples/modules](../examples/modules)
  while it ran: 2083 rows of text in 30 s, none refused, the text right on the glass; a wrong address and crossed wires
  are told as errors.
- `++dfu` and the console's DFU installer (in Node): the ROM's DFU device up in a second, 27 kB written and compared in
  7.5 s, the board back 0.8 s after, the log kept. The program was built by the browser's compiler (in Node too). Another build of
  it ran from RAM through the J-Link, and the reset pin brought the flash's program back.
- Sleep, `sleep.tc` 15 of 15: 2 and 25 s with the RAM kept, 3 and 25 s deep, ten times both in turn, the watchdog as quick as
  before after them. The clock went 0.6 to 0.9 % off a computer's without a crystal, and 7 ms in 14 s with one. Woken by a
  serial line's edge 0.4 and 0.7 ms after it had fallen asleep, six times of six; the same line not watched: the whole 900 ms.
  Of a sleep of 0.9 s the core ran some 20 µs. A deep sleep of 45 s; the reset pin in the middle of one. The current has not
  been measured.

Not run yet: the supply cut in the middle of a write, PWM, the UARTs and SPI on a wire, the web pages themselves with
this board.
