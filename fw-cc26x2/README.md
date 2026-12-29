# fw-cc26x2

craftcore for Texas Instruments' CC26x2 chips: the CC2652R so far, as on the CC26x2R LaunchPad.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (UART0, 115200 baud, 8N1). On a LaunchPad that is the first of the two serial ports of
  its XDS110: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring
  from the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's IEEE 802.15.4 address, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts within four seconds. It stops while a
  debugger holds the core.
- `++last`: what started the chip (the watchdog, a software reset, power on, the reset pin); after a fault, the address
  of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang` stops the program on
  purpose, `++hang fault` in a fault.
- A log of events that outlives restarts, though not a power cut: `++log` lists the newest 20 of 64, each start with its
  cause, a new version of the program, and the device's own (`craft_log()` in [common/log.h](../common/log.h)).
- The chip's configuration (CCFG) at the end of the flash, with the debug port open and the ROM's serial boot loader
  off.
- No update bootloader: a program goes in through the debug port, over JTAG. The console's **Debug probe** section,
  with the LaunchPad's own XDS110, writes the `.hex`.

The core runs at 48 MHz, from the chip's own oscillator until the radio is first used, then from the crystal.

## The radio: ++radio

IEEE 802.15.4 at 2.4 GHz, the radio under Thread and Zigbee, as a sniffer that can also send:

| | |
| --- | --- |
| `++radio` | the channel, whether it listens, and the counts of frames |
| `++radio ch 15` | the channel, 11 to 26 |
| `++radio listen [on\|off]` | every frame on the channel as a line, until `off` |
| `++radio scan [ms]` | the signal strength on all sixteen channels, strongest and mean, ms on each (default 100) |
| `++radio power 0` | transmit power in dBm: -20, -15, -10, -5, or 0 to 5 |
| `++radio send HEX` | one frame, without its FCS |

A received frame looks like this; what follows `len` is the frame itself in hex:

```
rx ch15 -52dBm data seq 23 pan 1a2b 0x0001>0xffff ack zigbee len 41 618817...
```

It names the frame's type, addresses and, where the frame lets it be seen, what runs on top: Thread, 6LoWPAN or
Zigbee. Nothing is decrypted. Every frame is shown, whoever it is for, also those with a wrong checksum (`bad-crc`).
The serial port carries some thirty long frames a second; thirty-two wait in RAM, and what does not fit is counted as
`dropped`. The radio starts at the first `++radio`; a program that never asks for it leaves it without power.
The command is `common/ieee154.c`, the chip's part `src/radio154.c`.

## Restarts and the debugger

A debugger powers the chip's JTAG part, which then stays on until a reset by the pin. While it is on, the boot ROM
waits for the debugger after every other reset, and no program starts. So:

- the debug page resets the chip by its pin and leaves JTAG off until it next asks something of the chip;
- `++rst` starts the program again by itself when JTAG is on, without the ROM;
- a restart by the watchdog while JTAG is on stops in the ROM: press the LaunchPad's reset button.

## Building

```sh
cmake -S examples/hello-cc26x2 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-cc26x2/toolchain.cmake
ninja -C build          # build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `cc2652` | the board's name in `++fw` and `++id` |
| `CRAFT_LED` | `DIO7` | the LED's pin, `DIO7-` for one that lights low, empty for none |
| `CRAFT_UART` | `DIO3,DIO2` | TX and RX pins of the UART |
| `CRAFT_LOG` | `ON` | the log of events, 2.4 kB of program; `OFF` for none |

The defaults are the LaunchPad's: the green LED on DIO7 (the red one is on DIO6), the XDS110's serial port on DIO3
(TX) and DIO2 (RX). The buttons are on DIO13 and DIO14. Each LED is joined to its pin by a jumper on the
board: without it the LED stays dark.

The build fetches Arm's CMSIS core headers, and the register headers, start-up trims and radio patch of TI's driver
library, file by file, each checked against its SHA-256; see NOTICE.

From the command line a program goes in through the LaunchPad's XDS110 with [tools/flash.sh](tools/flash.sh) (Node 20 and
its package `usb`), the console's own debug code run in Node:

```sh
npm install usb
sh fw-cc26x2/tools/flash.sh build/hello.hex L1100ABC      # the XDS110's serial number
```

## Tested

On a CC26x2R LaunchPad (CC2652R): installed with the console's debug probe code through the board's XDS110 (16 kB in
1.1 s), `++ver`, `++id`, `++temp`, `++vdd`, `++pin`, `++watch`, `++led` and `++rst` (with JTAG on and off) over its
serial port, and the watchdog restarting a core left in a loop. Built and written from the IDE in Chrome.

The radio, on the same board: a Zigbee network's secured commands and their acknowledgements received, beacon requests
sent and answered by a Zigbee coordinator each time, all sixteen channels scanned for a second each with the watchdog
running, and `++rst` with the radio on, with JTAG on and off.

The suites of [examples/hello-cc26x2](../examples/hello-cc26x2/tests): provisioning, health, the log, and endurance (a hundred
restarts, five faults and five hangs brought back by the watchdog, 5000 lines, an hour of questions every ten seconds without
a missing answer or a restart). `++last` tells `++rst`, the reset pin, the
watchdog, a fault and power on apart; the log stays through all of them but the last, after which it begins again.
