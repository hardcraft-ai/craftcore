# fw-stm32: craftcore on an STM32

The same device interface as on a Pico ([common/craft.h](../common/craft.h)), on STM32F0 chips with USB: the
STM32F042 (32 kB flash, 6 kB RAM) and the STM32F072 (128 kB, 16 kB). A device gets:

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

- the line protocol on a USB serial port (CDC), with `++id`, `++ver`, `++fw`, `++led`, `++up`, `++rst` and `++help`;
- `++dfu`: a restart into the chip's own USB DFU bootloader in ROM, through which the next program is installed
  (the [console](../console) does it from the browser, or `dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D x.bin`);
- the independent watchdog (IWDG) from the start: a device that stops calling `craft_poll()` restarts within 5 s;
- no crystal needed: the clock is the chip's 48 MHz oscillator, kept on the host's USB frames.

## Building a device

```sh
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<craftcore>/fw-stm32/toolchain.cmake -DCRAFT_CHIP=stm32f072xb
ninja -C build          # build/<target>.bin (at 0x08000000, for DFU) and .hex
```

In the device's `CMakeLists.txt`, after `project()`:

```cmake
include(<craftcore>/fw-stm32/craftcore.cmake)
add_executable(mydevice main.c)
craft_firmware(mydevice VERSION 0.1.0)
```

| Option | |
|---|---|
| `CRAFT_CHIP` | `stm32f042x6` or `stm32f072xb` |
| `CRAFT_BOARD` | the board's name in `++fw` and `++id`; the chip's by default (`stm32f072`) |
| `CRAFT_LED` | the LED's pin, `PA5`, or `PA5-` for one that lights when the pin is low; none by default |

The device writes to the chip's registers through ST's CMSIS header (`stm32f0xx.h`), and times things with
`craft_ms()`. The C library is newlib's small one: `printf` has no floating point. [examples/hello-stm32](../examples/hello-stm32)
is a whole device.

## What the build fetches

Arm's CMSIS core headers, ST's device headers for the STM32F0 and TinyUSB (the USB stack), each at a fixed release
and checked against its SHA-256 before use; none of them is kept in this repository ([NOTICE](../NOTICE)). Give
`-DFETCHCONTENT_BASE_DIR=<folder>` to keep them between builds.

## How ++dfu gets to the ROM

On an STM32F072 the program leaves a word in RAM and restarts; the next start finds it before anything else is set
up, maps the ROM at address 0 and jumps into its bootloader. An STM32F042's ROM decides for itself where to boot and
goes back to the flash when it is started that way, so there `++dfu` erases the first flash page (from RAM, as the
program runs from that page) and reloads the option bytes: the ROM finds the flash empty and stays in its
bootloader. Installing a program writes the page again; until then the board comes up in DFU at every start.

## Not yet

An update bootloader (installing over the line protocol, `.fw`, as on a Pico), other STM32 families, Bluetooth or
Wi-Fi.
