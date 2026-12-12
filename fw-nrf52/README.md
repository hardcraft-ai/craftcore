# fw-nrf52: craftcore on an nRF52840

The same device interface as on a Pico ([common/craft.h](../common/craft.h)), on nRF52840 boards that carry the
Adafruit nRF52 UF2 bootloader: the Seeed XIAO nRF52840 (and its Sense), Adafruit's Feather nRF52840 and others
like them. A device gets:

- the line protocol on a USB serial port (CDC), with `++id`, `++ver`, `++fw`, `++led`, `++rst` and `++help`;
- `++uf2`, or a 1200 baud touch on its port, to restart into the board's bootloader: its drive takes a `.uf2`, and
  the [console](../console) installs over the bootloader's serial port from the browser;
- the watchdog from the start: a device that stops calling `craft_poll()` restarts within 5 s.

The bootloader keeps Nordic's SoftDevice (S140 7.x) in flash up to 0x27000; the program starts there and does not
use the SoftDevice yet, so Bluetooth is still to come.

## Building a device

```sh
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<craftcore>/fw-nrf52/toolchain.cmake -DCRAFT_BOARD=xiao_nrf52840
ninja -C build          # build/<target>.uf2 for the drive, .bin (from 0x27000) and .hex
```

In the device's `CMakeLists.txt`, after `project()`:

```cmake
include(<craftcore>/fw-nrf52/craftcore.cmake)
add_executable(mydevice main.c)
craft_firmware(mydevice VERSION 0.1.0)
```

| Option | |
|---|---|
| `CRAFT_BOARD` | `xiao_nrf52840` (its red LED, P0.26) or `nrf52840` (no LED) |
| `CRAFT_LED` | another LED pin: `P0.26`, or `P0.26-` for one that lights when the pin is low |

The device writes to the chip's registers through Nordic's headers (`nrf.h`), and times things with `craft_ms()`.
The C library is newlib's small one: `printf` has no floating point. [examples/hello-nrf52](../examples/hello-nrf52)
is a whole device.

## Installing

- From the browser: the console's *Build and install*, or *Install a file* with a `.uf2`.
- By hand: press the reset button twice (the LED pulses, a drive such as XIAO-SENSE appears) and copy the `.uf2`
  onto it; macOS may report an error at the end, as the board restarts as soon as the last block is in.

## What the build fetches

Arm's CMSIS core headers, Nordic's nrfx (the nRF52840's register headers, and its start-up code with the chip's
errata fixes) and TinyUSB, each at a fixed release and checked against its SHA-256; none of them is kept in this
repository ([NOTICE](../NOTICE)).

## Not yet

Bluetooth (through the SoftDevice), an update bootloader of craftcore's own, other nRF52 chips.
