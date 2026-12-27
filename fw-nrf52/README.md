# fw-nrf52: craftcore on an nRF52840

The same device interface as on a Pico ([common/craft.h](../common/craft.h)), on nRF52840 boards that carry the
Adafruit nRF52 UF2 bootloader: the Seeed XIAO nRF52840 (and its Sense), Adafruit's Feather nRF52840 and others
like them. A device gets:

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

- the line protocol on a USB serial port (CDC), with `++id`, `++ver`, `++fw`, `++led`, `++up`, `++rst` and `++help`;
- `++uf2`, or a 1200 baud touch on its port, to restart into the board's bootloader: its drive takes a `.uf2`, and
  the [console](../console) installs over the bootloader's serial port from the browser;
- the line protocol on Bluetooth LE too, through the same service as on a Pico W (its name ends in the last digits of
  the serial number, as `++id` prints it), and `++ble` for its state;
- an encrypted Bluetooth link, as on a Pico W: the command takes only an encrypted link, and pairing is LE Secure
  Connections "just works" (P-256 Diffie-Hellman; a peer that offers only legacy pairing is turned away). Up to
  eight bonds are kept in the first page of the flash kept for data (0xED000), which the bootloader leaves alone
  when it installs a program; `++ble forget` (over USB or an encrypted link) forgets them. A computer that keeps
  its own key then refuses the device ("peer removed pairing information"): remove the device in the computer's
  Bluetooth settings too, and it pairs again;
- the watchdog from the start: a device that stops calling `craft_poll()` restarts within 5 s. `++last` says what
  started the chip (the watchdog, a software reset, the reset pin, power on); after a fault, the address of the
  instruction too. `++hang [fault]` stops the program on purpose (over USB or an encrypted link);
- a log of events over its restarts: `++log`, the newest 16, in RAM that neither a start nor the UF2 bootloader
  clears; power off empties it, and on an nRF5340 and an nRF52832 the reset pin too, which takes the RAM's contents
  ([how it works](../fw-stm32g0/README.md#the-log-of-events)).

The bootloader keeps Nordic's SoftDevice (S140 7.3) in flash up to 0x27000, and the program starts there. With
Bluetooth on (the default) the program enables the SoftDevice: it keeps RAM below 0x20006000, the radio, RTC0,
TIMER0, the clocks and POWER, and the interrupt priorities 0, 1 and 4; the program's own interrupts take 2, 3, 5, 6 or
7, and its calls for what the SoftDevice keeps go through it (`sd_temp_get()` in place of TEMP, for instance, as
[hello-nrf52](../examples/hello-nrf52) does). A start in which the SoftDevice hangs is followed by one without
Bluetooth, which `++ble` reports; `++rst` tries again.

## Nordic's nRF52 DK

`CRAFT_BOARD=nrf52dk` builds for Nordic's nRF52 DK (PCA10040, an nRF52832: 512 kB flash, 64 kB RAM; the program
keeps to the lower 32 kB, which the early chips of the preview kit PCA10036 take writes in). The chip has no USB, and the
board no bootloader:

- the line protocol goes on UART0 at 115200 baud (P0.06 TX, P0.08 RX), which the DK wires to the serial port of its
  own J-Link: the computer sees a USB serial port, and the console's *Connect over USB* opens it;
- the program starts at address 0, without a SoftDevice, so no Bluetooth; it is written through the debug port with
  the DK's own J-Link (the console's *Debug probe*, or the IDE's *Build and write*): the build writes a `.bin` from 0
  and a `.hex`, no `.uf2`;
- LED1 on P0.17 is the device's LED; LED2–LED4 (P0.18–P0.20) and buttons 1–4 (P0.13–P0.16, with the pin's pull-up)
  are the program's; P0.21 is reset: the program makes it that at its first start, in a UICR that says nothing of it
  yet (a chip fully erased, or new), as the chip has it as an ordinary pin until then;
- the crystal is started at power-up, so the baud rate is right.

## Nordic's nRF5340 DK

`CRAFT_BOARD=nrf5340dk` builds for the application core of Nordic's nRF5340 DK (PCA10095: 1 MB flash, 512 kB RAM).
The line protocol is on the chip's own USB, as on an nRF52840 board, but there is no bootloader:

- plug a cable into the connector marked *nRF5340 USB* as well as the J-Link one: the first is the device's serial
  port (USB ID 1915:520F), the second the debug probe the program is written through (`.bin` from 0 and `.hex`);
- the network core, which has the radio, stays in reset: no `++radio` and no Bluetooth yet, and no `++temp` either,
  as the temperature sensor is the network core's too (the example's `++watch` gives the supply instead);
- the last 4 kB of RAM are left out: Nordic's start-up code copies the chip's FICR there;
- the start-up code keeps the debug port open as the UICR's APPROTECT says. Write the program without erasing the
  whole chip, so that the UICR keeps its "unprotected" value; a chip that has locked itself is opened again by a
  full erase through the probe;
- LED1 on P0.28 is the device's LED; LED2–LED4 (P0.29–P0.31) and buttons 1–4 (P0.23, P0.24, P0.08, P0.09) are the
  program's.

## Nordic's DKs from the command line

```sh
sh fw-nrf52/tools/flash.sh build/hello.bin 000960123456     # writes a program, checks it and starts it
sh fw-nrf52/tools/reset.sh 000960123456 pin                 # or core
```

The number is the J-Link's serial number. The tools need Node 20 or later with the package `usb`
([jlink.mjs](../fw-efr32/tools/jlink.mjs)). They erase only the pages the program needs: the UICR and the nRF5340's
network core stay as they are.

## The radio as an nRF24L01+ talks

Without Bluetooth (the DK, or a build with `CRAFT_BLE=OFF`) the radio is free, and `esb.h` sends and receives packets as an
nRF24L01+ does: Enhanced ShockBurst with the dynamic length, acknowledgements and retries, or the fixed-length ShockBurst.
Channel, rate (250, 1000, 2000 kbit/s), address (3–5 bytes, given as the nRF24's address registers take them: the least
significant byte first), CRC (1 or 2 bytes) and power are settings. On the line:

- `++radio` shows the settings and counts; `++radio set ch=78 rate=250 addr=e7e7e7e7e7 ...` changes them;
- `++radio listen on` prints each packet heard as `rx HEX rssi -NN pid N`; `++radio send ADDR HEX [noack]` sends one;
- `++radio carrier [ms]` sends the bare carrier at the channel's centre, for a frequency or power check with a receiver.

The nRF24L01+ sends the no-acknowledge bit the other way round from its data sheet (1 asks for an acknowledgement).
Some copies of the chip follow the data sheet: with those, `clone=1`, or they take each request for an acknowledgement
as none and never answer.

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
| `CRAFT_BOARD` | `xiao_nrf52840` (its red LED, P0.26), `nrf52840` (no LED), `nrf52dk` or `nrf5340dk` (Nordic's DKs, above) |
| `CRAFT_LED` | another LED pin: `P0.26`, or `P0.26-` for one that lights when the pin is low |
| `CRAFT_LOG` | `ON` (the default) for the log of events in RAM, `OFF` for none |
| `CRAFT_BLE` | `ON` (the default) for Bluetooth LE through the SoftDevice, `OFF` for a device without it |

The device writes to the chip's registers through Nordic's headers (`nrf.h`), and times things with `craft_ms()`.
The C library is newlib's small one: `printf` has no floating point. [examples/hello-nrf52](../examples/hello-nrf52)
is a whole device.

## Installing

- From the browser: the console's *Build and install*, or *Install a file* with a `.uf2`.
- By hand: press the reset button twice (the LED pulses, a drive such as XIAO-SENSE appears) and copy the `.uf2`
  onto it; macOS may report an error at the end, as the board restarts as soon as the last block is in.

## What the build fetches

Arm's CMSIS core headers, Nordic's nrfx (the nRF52840's register headers, and its start-up code with the chip's
errata fixes), TinyUSB and, with Bluetooth, the SoftDevice's headers (from the sources of the Adafruit bootloader,
which carry the S140 7.3.0 the bootloader keeps) and micro-ecc for the pairing's P-256, each at a fixed
release and checked against its SHA-256; none of them is kept in this repository ([NOTICE](../NOTICE)).

## Not yet

Pairing with a passkey (for a device with a display or keypad), an update bootloader of craftcore's own, other nRF52 chips,
the nRF5340's network core (its radio).
