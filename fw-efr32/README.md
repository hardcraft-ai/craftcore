# fw-efr32

craftcore for Silicon Labs chips: the EFR32MG22 (Series 2), as on the xG22 Explorer Kit, the EFR32MG24 (Series 2),
as on the xG24 Pro Kit, and the SiMG301 (Series 3), as on the SixG301 Explorer Kit.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (EUART0, on an EFR32MG24 and a SiMG301 EUSART0; 115200 baud, 8N1). On a Silicon Labs kit that is the serial port of the kit's
  own J-Link: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring
  from the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's EUI-64, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The WDOG0 watchdog, from the 1 kHz ULFRCO, fed in `craft_poll()`: a device that stops calling it restarts within
  about four seconds. It stops while a debugger holds the core.
- `++last` says why the chip started (power on, the reset pin, `++rst` or a debugger, the watchdog), and after a fault the
  address of the instruction that made it, for `arm-none-eabi-addr2line -e hello.elf ADDRESS`. `++hang` and `++hang fault`
  stop the program on purpose, to try the watchdog.
- On a SiMG301 and EFR32MG24, a log of events that outlives restarts, power cuts and a new program: `++log` ([below](#the-log-of-events)).
- On a SiMG301, an IEEE 802.15.4 sniffer that can also send: `++radio` (below).
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section, with the
  kit's own J-Link (or any J-Link or CMSIS-DAP probe on the SWD pins), writes the `.bin` at the start of the flash (0, on an EFR32MG24 0x08000000, on a SiMG301 0x01000000), or the `.hex`,
  page by page, leaving pages that already hold it.

The chip runs from its own oscillators as a restart leaves them (the core on the 20 MHz FSRCO, the peripherals on the
19 MHz HFRCO; a SiMG301 all on its 38 MHz HFRCO), so no crystal is needed
until the radio of a SiMG301 is first used. The radios of the EFR32MG22 and EFR32MG24 are not used.

## SiMG301: what is different

- **The serial port's speed.** The kit's J-Link runs the chip's side of its serial port at a speed stored in the kit
  (Silicon Labs' VCOM setting), whatever the computer asks for: 115200 baud as documented, 1 Mbaud on the kit tested.
  The firmware finds which of the two it is from what comes in: after power-up the first line sent may be lost, and
  from then on, over restarts and other programs of craftcore, it answers (kept in the last word of the backup RAM).
- **Writing the flash.** The flash is a chip of its own in the package, encrypted, and written only by the chip's
  Secure Engine, which erases a code region as a whole: the first, 32 kB, or the second, 1984 kB. A program that fits
  in the first leaves the second as it is. By Silicon Labs' documentation every erase of a region takes one of some
  65 000 one-time counters of the chip: plenty for work by hand, not for a test that installs in a loop. A program
  the chip already holds is not written again. The regions are left open, as closing one takes a counter too.
- **Code runs from RAM.** The flash keeps the program, and the start copies code, constants and the vector table into
  the 512 kB RAM (`CRAFT_CODE_IN_RAM`, on by default here). Measured on the kit: a small loop takes the same cycles
  either way, as it fits in the cache; 100 kB of straight code runs 8 times faster from RAM (35 800 cycles against
  286 900 from the flash).
- What the kit came with is overwritten, its first region at least: read it out first if you want it back.

- **Flash for data.** Beside the two code regions the chip has 1636 kB of flash for data, from 0x011F8000, in pages of
  4 kB that are erased one at a time (measured on the kit: 28 ms to erase a page, 80 ms to write one). The log
  of events has the last two pages.
- **The reset pin clears the RAM.** Over a restart by the core or the watchdog the RAM keeps what it had; over the reset
  pin it does not. The 128 bytes of backup RAM keep over both.

## The log of events

`++log` lists what happened to the device, the newest 20 entries: each start with its cause, a new version of the
program, and the device's own events (`craft_log()` in [common/log.h](../common/log.h)). `++log 40` gives everything from
entry 40 on, `++log clear` empties it (over a trusted link only). How it works and what a listing looks like:
[fw-stm32g0](../fw-stm32g0/README.md#the-log-of-events).

On a SiMG301 it is in the last 8 kB of the flash for data (two pages, 510 entries), away from the program's regions, and costs 3.7 kB of
program. An entry takes 1.6 ms to write, during which the main loop waits. `-DCRAFT_LOG=off` leaves it out. A program run
from RAM (`CRAFT_RAM_RUN`) writes the same log as the one in the flash.

On an EFR32MG24 it is in the last 16 kB of the flash (two pages, 1022 entries), which the program then cannot have, and
costs 3.5 kB of program. A program run from RAM leaves it alone and has none. An EFR32MG22 can have the same with
`-DCRAFT_LOG=flash`; it is off there as long as it has not been run on one.

## The radio of a SiMG301: ++radio

IEEE 802.15.4 at 2.4 GHz, the radio under Thread and Zigbee. The command is the one of
[fw-cc26x2](../fw-cc26x2/README.md#the-radio-radio), from `common/ieee154.c`: `++radio listen`, `scan`, `ch`, `power`,
`send`. Transmit power here is -14, -8, -5, -2, or 0 to 10 dBm.

The chip's part is `src/radio154.c`, over RAIL, Silicon Labs' radio library; `src/rail_glue.c` gives the library the
few things it wants of the rest of their SDK. The radio and its 38.4 MHz crystal start at the first `++radio`. The
crystal's tuning is the kit's (`CRYSTAL_CTUNE` in `radio154.c`): another board needs its own. The library takes some
70 kB of flash and of RAM, and makes a program larger than the first code region, so that an install erases the
second too and takes some 15 s; **Run in RAM** takes 2. `-DCRAFT_RADIO154=OFF` leaves it out.

## Building

```sh
cmake -S examples/hello-efr32 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-efr32/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_CHIP` | `efr32mg22e224f512im40` | the part; for the xG24 Pro Kit's 20 dBm board `efr32mg24b220f1536im48`, for the SixG301 Explorer Kit `simg301m104lil` |
| `CRAFT_LED` | `PA4` | the LED's pin, `PA4-` for one that lights low, empty for none |
| `CRAFT_UART` | `PA5,PA6` | TX and RX pins of the UART |
| `CRAFT_HIGH` | empty, on an EFR32MG24B220 `PB0` | a pin held high from the start, for what the board switches with it |
| `CRAFT_CODE_IN_RAM` | `OFF`, on a SiMG301 `ON` | copy the program into RAM at the start and run it there |
| `CRAFT_RADIO154` | `OFF`, on a SiMG301 `ON` | `++radio`, with Silicon Labs' radio library |
| `CRAFT_LOG` | `flash`, on an EFR32MG22 `off` | the log of events: `flash` or `off` |
| `CRAFT_BOARD` | `efr32mg22` | the board's name in `++fw` and `++id` |

The defaults are the xG22 Explorer Kit's: LED0 on PA4, the J-Link's serial port on PA5 (TX) and PA6 (RX). With an
EFR32MG24B220 they are the xG24 Pro Kit's with its 20 dBm radio board, BRD4187C: LED0 on PB2, the serial port on PA8 (TX)
and PA9 (RX), and PB0 high, which joins that port to the J-Link; with any other EFR32MG24 the xG24 Explorer Kit's: LED on
PA4, the serial port on PA5 and PA6 (not tried). With a SiMG301 they are the SixG301 Explorer Kit's: LED0 on PD3, the serial port on PB2 (TX) and PB0 (RX), board `simg301`.

The build fetches Arm's CMSIS core headers and Silicon Labs' device headers for the chip's family (one folder of their
Simplicity SDK, file by file, each checked against its SHA-256), for a SiMG301 their radio library too; see NOTICE.

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM, to try a change without writing the flash: a debug
probe loads it and starts it ([common/ramrun.cmake](../common/ramrun.cmake); the IDE's **Run in RAM** does all of it).
A restart goes back to the program in the flash.

## Installing from the command line

```sh
npm install usb                                              # once; or CRAFT_NODE_MODULES=a node_modules folder that has it
sh fw-efr32/tools/flash.sh build/hello.bin 000440123456      # the serial number of the kit's J-Link
node fw-efr32/tools/jlink.mjs 000440123456 info              # also: ram FILE.bin, reset core, reset pin
```

The console's own debug-port code, run in Node (20 or later): nothing of SEGGER's or Silicon Labs' tools is needed. Only
the J-Link named is opened. Tried on macOS with the SixG301 Explorer Kit.

## Tested

On an xG22 Explorer Kit (EFR32MG22E224F512IM40): installed with the console's debug probe code through the kit's
J-Link (8 kB in 0.8 s), `++ver`, `++id`, `++temp`, `++pin`, `++watch`, `++led` and `++rst` over the kit's serial
port, and the watchdog restarting a core left in a loop.

On a BG22 Explorer Kit (EFR32BG22C224, the same chip but for its radio's protocols, with the EFR32MG22's program as it is):
the same, and program modules. Its LED was not seen to light.

On an xG24 Pro Kit with the BRD4187C radio board (EFR32MG24B220F1536IM48): the same commands and the watchdog, the program
written through the kit's J-Link (24 kB in 1.1 s) and run from RAM, and program modules loaded over the serial port
([tools/mod](../tools/mod/README.md)). With the suites, through the tools above (0.1.1): `health.tc` 8 of 8, the reset pin among them,
`provision.tc` 4 of 4, `log.tc` 14 of 14: each start with its cause, repeated starts counted, by the reset pin too, 1500
events round the two pages with the newest 997 whole, and the reset pin pulled 10 times in the middle of writing, with
no false entry after it. `++last` gave a fault's address in the flash.

On a SixG301 Explorer Kit (SiMG301M104LIL): the same commands and the watchdog, the program written through the kit's
J-Link (12 kB in 0.8 s, left alone in 0.2 s when unchanged; 8.5 kB into RAM and started in 0.3 s), the serial port at 1 Mbaud found by itself. Not tested at
115200 baud, as that kit's J-Link does not run at it.

Its radio: frames of a Thread network received (three minutes: 241 frames, 3 with a wrong checksum, none dropped);
frames to and from a CC2652R LaunchPad running the same command, at every power but the lowest, where most
were lost (that LaunchPad had no antenna); a Zigbee coordinator answering a beacon request. Not tested: long runs
over temperature, range, the output power against an instrument.

With the suites, on the same SixG301 kit through the tools above (0.1.1): `provision.tc` 4 of 4 (written, read back and
answering in 1.5 s without the radio, 15.6 s with it, two regions erased), `health.tc` 8 of 8, the reset pin among them,
`radio154.tc` 34 of 34 next to a Thread network. `log.tc` 14 of 14: each start with its cause, repeated starts counted, by the
reset pin too, 1500 events round the two pages with the newest 489 whole, and the reset pin pulled 10 times in the middle
of writing, some 250 events in, with no false entry after it. The log stayed over an install. `endurance.tc` 112 of 112: 100
restarts, 5 faults, 10 hangs, 5000 lines back whole (the slowest 6.7 ms) and an hour of commands, 349 rounds, with no
restart of its own. With the kit unplugged and plugged in again the log was whole, and the new start in it as "power on".

On an xG24 Pro Kit (EFR32MG24B220, 0.1.1), the same suites: `provision.tc` 4 of 4, `health.tc` 8 of 8, `log.tc` 14 of 14,
`endurance.tc` 112 of 112: 5000 lines back whole (the slowest 33.9 ms) and an hour of commands, 349 rounds, with no
restart of its own. Its log too was whole after the kit was unplugged and plugged in again, the new start in it as "power on".

Not tested: a power cut in the middle of writing the log, the log and `++last` on an EFR32MG22 (built only),
the tools on Linux.
