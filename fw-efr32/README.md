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
  4 kB that are erased one at a time (measured on the kit: 28 ms to erase a page, 80 ms to write one). craftcore
  does not use it yet.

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

## Tested

On an xG22 Explorer Kit (EFR32MG22E224F512IM40): installed with the console's debug probe code through the kit's
J-Link (8 kB in 0.8 s), `++ver`, `++id`, `++temp`, `++pin`, `++watch`, `++led` and `++rst` over the kit's serial
port, and the watchdog restarting a core left in a loop.

On a BG22 Explorer Kit (EFR32BG22C224, the same chip but for its radio's protocols, with the EFR32MG22's program as it is):
the same, and program modules. Its LED was not seen to light.

On an xG24 Pro Kit with the BRD4187C radio board (EFR32MG24B220F1536IM48): the same commands and the watchdog, the program
written through the kit's J-Link (24 kB in 1.1 s) and run from RAM, and program modules loaded over the serial port
([tools/mod](../tools/mod/README.md)).

On a SixG301 Explorer Kit (SiMG301M104LIL): the same commands and the watchdog, the program written through the kit's
J-Link (12 kB in 0.8 s, left alone in 0.2 s when unchanged; 8.5 kB into RAM and started in 0.3 s), the serial port at 1 Mbaud found by itself. Not tested at
115200 baud, as that kit's J-Link does not run at it.

Its radio: frames of a Thread network received (three minutes: 241 frames, 3 with a wrong checksum, none dropped);
frames to and from a CC2652R LaunchPad running the same command, at every power but the lowest, where most
were lost (that LaunchPad had no antenna); a Zigbee coordinator answering a beacon request. Not tested: long runs
over temperature, range, the output power against an instrument.
