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

The core and its parts run at 80 MHz from a PLL on the chip's own oscillator. The low-power modes are not used yet.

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

The build fetches Arm's CMSIS core headers, ST's device headers for the family and TinyUSB, each checked against its
SHA-256; see NOTICE. With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM
([common/ramrun.cmake](../common/ramrun.cmake)); it has 48 kB for itself there.

To write a program with a J-Link: `sh fw-stm32l4/tools/flash.sh build/hello.bin PROBE`, PROBE the J-Link's serial number.
Only the pages that change are erased. `tools/reset.sh PROBE core|pin` starts the chip again.

## Tested

It builds; nothing of it has run on a board yet. The suites for it are in
[examples/hello-stm32l4/tests](../examples/hello-stm32l4/tests).
