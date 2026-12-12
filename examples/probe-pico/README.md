# probe-pico

A Raspberry Pi Pico as a CMSIS-DAP v2 SWD probe. The browser console's **Debug probe** section uses it over WebUSB,
and so can any debugger that speaks CMSIS-DAP (pyOCD, OpenOCD, probe-rs).

## Wiring

| Pico | target |
| --- | --- |
| GP2 | SWCLK |
| GP3 | SWDIO |
| GP1 | nRESET (optional) |
| GND | GND |

The pins are the same as Raspberry Pi's own probe firmware uses, so a Pico wired for that works as it is. The target
has its own supply; the Pico does not sense it. The LED is on while a debugger is connected.

## Build

```sh
cmake -S . -B build -G Ninja -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico   # or pico2
ninja -C build        # build/probe-pico.uf2: hold BOOTSEL, plug the Pico in, copy the file to its drive
```

## What it does

- CMSIS-DAP v2 over a bulk vendor interface named `CMSIS-DAP v2`, with a Microsoft OS 2.0 descriptor so Windows
  needs no driver. USB ID 2E8A:000C, the ID of Raspberry Pi's RP2040 CMSIS-DAP firmware, which debuggers know.
- SWD only, driven from the processor's GPIO: Info, Connect, Transfer and TransferBlock (posted AP reads collected
  for the host, WAIT retried, value match), WriteABORT, SWJ Clock, Sequence and Pins, SWD Configure and Sequence.
  SWD Sequence is what selects one target of a multi-drop line (RP2040, RP2350).
- Two vendor commands: `0x80` swaps SWCLK and SWDIO (the console tries both orders when nothing answers, so the two
  wires may go on either way round; ground must be right), `0x81` restarts the Pico into its USB bootloader for a
  new firmware, without the BOOTSEL button.
- Packets of 64 bytes, four of them queued.
- Tested on a Pico 2 W against an STM32F103: the whole 32 kB flash read in 0.2 s, written and checked in 2.9 s.
- The watchdog is on: a hung probe restarts within a second.
