# craftcore

What every [Hardcraft](https://hardcraft.ai) adapter has in common, kept in one place: a device that is built on it
brings only what makes it that device.

[craftcore](https://hardcraft.ai/craftcore/) and its [browser IDE](https://hardcraft.ai/ide/) are part of [Hardcraft](https://hardcraft.ai): open bench tools for embedded developers, designed with AI.

> **Status:** taken out of [BusCraft](https://github.com/hardcraft-ai/buscraft) in December 2026, where all of it was
> written and tested first. BusCraft is the first device built on it, [ObdCraft](https://github.com/hardcraft-ai/obdcraft)
> the second.
>
> **Rust first:** new work here is written in Rust ([rust/](rust)). The C code stays for the boards it runs on and is
> maintained, but it is the legacy path. [More below](#rust-first).

## What a device gets

For a Raspberry Pi Pico (`fw-pico/`):

- **One line protocol on every link:** USB serial, a TCP socket (port 5025) and Bluetooth LE. Lines starting with
  `++` are commands; every other line belongs to the device.
- **A name of its own:** `mydevice-xxxxxx`, from the board's serial number. It is the host name, the mDNS name and
  the end of the Bluetooth name, and `++id` prints it. A UDP datagram `++id` to port 5025, usually broadcast, is
  answered by every adapter on the network.
- **Wi-Fi settings** that can only be changed over USB or Bluetooth, stored encrypted.
- **Firmware update** over the same protocol (`++fw`), on the RP2040 and the RP2350 through a bootloader with a staging slot: a new
  image starts on trial and the previous one comes back by itself if it is not confirmed.
  Where the sender knows the program that runs, only the changes go over the line, a few per cent of the image
  ([common/delta.h](common/delta.h)); on the ESP32 as well, not yet in the Rust craftcore.
  Tried on a Pico W and a Maker ESP32. hello with a small change, sent over USB: 7 s instead of 15 s on the Pico W, whose
  bootloader then takes its 21 s to exchange the programs either way, and 13 s instead of 137 s on the ESP32. Over
  Bluetooth LE a line of `++fw data` must fit one write (244 bytes with an MTU of 247) on a Pico, which ends a line with every write.
- A watchdog, and the tools to pack, send and test images.

Boards without a radio get the same over USB alone; Pimoroni's Tiny 2040 is one, with its own pins and LEDs known.

For an STM32F042 or STM32F072 (`fw-stm32/`, [its README](fw-stm32/README.md)): the same line protocol and name over
USB, the watchdog, and `++dfu` into the chip's own USB DFU bootloader, through which the console installs the next
program. No update bootloader of its own yet.

For an nRF52840 board with the Adafruit UF2 bootloader, such as the Seeed XIAO nRF52840 (`fw-nrf52/`,
[its README](fw-nrf52/README.md)): the same over USB, and `++uf2` or a 1200 baud touch into the board's bootloader,
through whose serial port the console installs the next program, and the line protocol on Bluetooth LE through
Nordic's SoftDevice, encrypted and bonded as on a Pico W.

For an EFR32MG22 or EFR32MG24, such as Silicon Labs' xG22 Explorer Kit and xG24 Pro Kit (`fw-efr32/`, [its README](fw-efr32/README.md)): the
chip has no USB, so the line protocol runs on a UART, the serial port of the kit's own J-Link; the name, the
watchdog and the LED as on the others. The console installs a program through the debug port with the same J-Link.

For a SiMG301, such as Silicon Labs' SixG301 Explorer Kit: the same, from the same `fw-efr32/`, and an IEEE 802.15.4
sniffer (`++radio`).

For an ESP32-S3, as on Adafruit's ESP32-S3 Feather, and an ESP32 (`fw-esp32/`, [its README](fw-esp32/README.md)): the
same over the chip's own USB serial port (an ESP32: UART0), with `++fw` as on a Pico, with Wi-Fi
and Bluetooth LE, built with Espressif's ESP-IDF.

For TI's CC2652R, as on the CC26x2R LaunchPad (`fw-cc26x2/`, [its README](fw-cc26x2/README.md)): the same on a UART,
the serial port of the LaunchPad's own XDS110, through which the console also installs programs, over JTAG.

For Analog Devices' MAX32657, as on the MAX32657EVKIT (`fw-max32/`, [its README](fw-max32/README.md)): the same on a
UART, the serial port of the kit's own J-Link, which installs programs too.

For Microchip's SAM E51 and PIC32CM MC, as on their Curiosity Nano boards (`fw-sam/`, [its README](fw-sam/README.md)): the same on a UART, the
serial port of the board's own debugger, which installs programs too.

For ST's STM32H563, as on the NUCLEO-H563ZI (`fw-stm32h5/`, [its README](fw-stm32h5/README.md)): the same on a UART, the
serial port of the board's own ST-LINK, which installs programs too. And for the STM32G071, as on the NUCLEO-G071RB
(`fw-stm32g0/`, [its README](fw-stm32g0/README.md)), and the STM32WBA55, as on the NUCLEO-WBA55CG
(`fw-stm32wba/`, [its README](fw-stm32wba/README.md)).

And in the browser, nothing installed: [the console](console) (**https://hardcraft-ai.github.io/craftcore/**) talks to
any of them over USB or Bluetooth and updates its firmware; with [hello](examples/hello) on a Pico it is the way to
try a Pico in a minute.

Drivers and applications can be loaded into a running program and taken out again, after Linux's insmod and rmmod:
[tools/mod](tools/mod). On a Pico several versions of each can wait in its flash, for trying one against another. They see the hardware (pins, timers, I2C, SPI, UART, ADC, PWM) the same way on every chip: [common/hal.h](common/hal.h). Which pins do
what on each chip, and its pitfalls, are in the `NOTES.md` of its `fw-*` folder, written for an AI (and a person) to
read first.

And for builds made of ready-made modules on jumper wires, [wiring](wiring): the wiring as data, drawn as a map of
wires in jumper colours, checked, and turned into the firmware's pin header and a KiCad schematic.

The modules themselves (pins, circuits, KiCad sheets, 3D shapes) are described once in
[ModuleCraft](https://github.com/hardcraft-ai/modulecraft); its sheets drop into a board as hierarchical sheets
(`pcbcraft schematic sheet BOARD --add SHEET`), a copy that remembers where it came from.

## Using it

```cmake
# after pico_sdk_init()
include(FetchContent)
FetchContent_Declare(craftcore GIT_REPOSITORY https://github.com/hardcraft-ai/craftcore.git GIT_TAG <commit>)
FetchContent_MakeAvailable(craftcore)
include(${craftcore_SOURCE_DIR}/fw-pico/craftcore.cmake)

add_executable(mydevice-pico src/main.c)
craft_firmware(mydevice-pico VERSION 0.1.0)
```

```c
#include "craft.h"

static bool command(const char *line) { /* "++" commands of the device; false if unknown */ }
static void line(const char *data, size_t len) { /* every other line */ }

CRAFT_MAIN {
    static const craft_device_t device = { .name = "mydevice", .title = "MyDevice", .what = "MyDevice adapter",
                                           .command = command, .line = line, .help = "++mine ...\n" };
    craft_init(&device);
    for (;;) craft_poll();
}
```

[common/craft.h](common/craft.h) is the whole interface, the same on every platform, and
[common/hal.h](common/hal.h) the hardware: a program written to the two is one file for every board, as
[hello](examples/hello/main.c) is. `CRAFT_MAIN` is `int main(void)`, or `void app_main(void)` where ESP-IDF calls that.

## Rust first

New work in craftcore is written in Rust: new boards, new features, and the libraries a device is built from. That is
where firmware is going. The compiler rules out whole kinds of faults that C leaves for the bench (a buffer overrun, a
pointer kept too long, two interrupts on one variable), waiting is written as `async` without an operating system
under it, and one tool builds, fetches libraries and tests. craftcore goes that way, and C does not come along as an
equal.

What that means here:

- **Rust is where things are added.** [rust/craftcore](rust/craftcore) is the crate: `no_std`, no dependencies, no
  `unsafe`. Its interface is made for Rust and not bent to fit C: handlers are `async`, the hardware is reached
  through embedded-hal and [Embassy](https://embassy.dev), a driver is an ordinary crate.
- **C is the legacy path.** `common/` and the `fw-*` platforms stay for the boards they run on, and faults in them are
  fixed. New features are not written there first, and some will not come there at all.
- **A host sees no difference.** The line protocol and the commands every device answers are the same in both, and
  `tests/run.sh` holds them to it: the same bytes go to the C code and to the crate, and every byte of their replies
  is compared.

Today the Rust side is young: the line protocol, the identity, firmware update over the protocol (`++fw`, on
Embassy's bootloader, with the trial and the way back), settings kept in flash (a secret among them sealed), and a
hello for a Seeed LoRa-E5 mini (STM32WLE5JC) that sends a LoRa packet on request, and one for a Raspberry Pi Pico
on its own USB. Most of the rest of this page (the other network links, loadable modules, the in-browser compiler)
is C only so far. [rust/README.md](rust/README.md) says what is there and what is not.

The browser is to compile Rust too, with nothing installed, as it does C. The back half works in a first trial: the
compiler the console already carries (LLVM as WebAssembly) took the Rust compiler's intermediate output, made a
program of it, and the program ran on a board. Running the Rust compiler itself in the browser is the part still to
do.

## What has been tested, and on what

| | |
|---|---|
| Line protocol on USB, TCP and Bluetooth; identity; discovery | In BusCraft on a Pico W (RP2040) with an instrument, and on a Pico 2 W (RP2350) without one |
| Update bootloader (RP2040) | In BusCraft on a Pico W: updates over USB and Bluetooth, return of an unconfirmed image, 42 restarts injected into the exchange |
| After the move into this repository | See the commit log: each claim above is repeated there as it is repeated on hardware |
| Boards without a radio | Builds; not run |
| STM32F042 and STM32F072 | hello on an STM32F042 board: the commands, `++dfu` into the ROM (DFU in under a second), the console's DFU code installing a program built by its in-browser compiler (one changed page in 1.6 s), the watchdog restarting a hung program in 5.6 s. The same on an STM32F072 board, where `++dfu` leaves the flash as it is (DFU in 0.1 s) and the watchdog restarts in 5.5 s |
| nRF52840 | hello on a Seeed XIAO nRF52840 Sense: the commands, `++uf2` and the 1200 baud touch into the bootloader (its drive in about 2 s), the watchdog restarting a hung program in 5.6 s (the bootloader lives with it running), a program from the in-browser compiler installed through the bootloader's serial port (18 kB in 1.3 s). With Bluetooth: the line protocol from a Mac over Bluetooth LE (MTU 247) and over USB at once, `++uf2` and the 1200 baud touch with the SoftDevice running, a program built in the browser installed and answering over Bluetooth. Encrypted: a Mac pairing by LE Secure Connections on its first write, the bond in flash encrypting again at once after a restart and after a new program is installed, `++uf2` over the encrypted link, `++ble forget` and pairing again |
| Rust (rust/) | The crate against the C line protocol on a desk: the same replies to the same 1910 bytes. hello on a LoRa-E5 mini: the commands over its serial port, `++rst`, LoRa packets seen on a spectrum receiver; not read by another radio. hello on a Pico: the commands over its own USB, `++rst`, to the boot ROM's drive and back, updates over `++fw` from a computer and from the browser console, the way back after an unconfirmed one |
| Update bootloader (RP2350, Arm) | The same bootloader in hello on a Pico 2 W: an update over USB (545 kB in 6.8 s, back on trial in 2.5 s), 36 restarts injected into the exchange and into the way back |

## Licences

Code Apache-2.0 ([LICENSE](LICENSE)). Original work only, as in every Hardcraft repository: no vendor code, no
copied documents.
