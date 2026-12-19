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
| GP26, through a divider | the target's supply (optional) |

The supply is measured on GP26 through a divider: 20 kΩ from the target's supply to GP26, 10 kΩ from GP26 to
ground. It reads up to about 9.9 V, and a wire put on 12 V by mistake does no harm (the ADC pins are not 5 V
tolerant, even on an RP2350). The console shows it as the target's supply, as with a J-Link. Without the divider the
reading means nothing.

The pins are the same as Raspberry Pi's own probe firmware uses, so a Pico wired for that works as it is. The target
has its own supply. The LED is on while a debugger is connected.

## Build

```sh
cmake -S . -B build -G Ninja -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico   # or pico2
ninja -C build        # build/probe-pico.uf2: hold BOOTSEL, plug the Pico in, copy the file to its drive
```

A probe that runs this firmware already needs no button: the vendor command `0x81` restarts it into the USB
bootloader, and `picotool load -x build/probe-pico.uf2` writes the new firmware and starts it. On macOS unmount the
bootloader's drive first (`diskutil unmount`): a mounted drive that vanishes at the restart can hang the system's FAT
driver.

## What it does

- CMSIS-DAP v2 over a bulk vendor interface named `CMSIS-DAP v2`, with a Microsoft OS 2.0 descriptor so Windows
  needs no driver. USB ID 2E8A:000C, the ID of Raspberry Pi's RP2040 CMSIS-DAP firmware, which debuggers know.
- SWD only, driven from the processor's GPIO: Info, Connect, Transfer and TransferBlock (posted AP reads collected
  for the host, WAIT retried, value match), WriteABORT, SWJ Clock, Sequence and Pins, SWD Configure and Sequence.
  SWD Sequence is what selects one target of a multi-drop line (RP2040, RP2350).
- Vendor commands: `0x80` swaps SWCLK and SWDIO (the console tries both orders when nothing answers, so the two
  wires may go on either way round; ground must be right), `0x81` restarts the Pico into its USB bootloader for a
  new firmware, without the BOOTSEL button, `0x82` reads the target's supply in millivolts.
- Packets of 64 bytes, four of them queued.
- Tested on a Pico 2 W against an STM32F103: the whole 32 kB flash read in 0.2 s, written and checked in 2.9 s.
  The supply read 3.19 V where a J-Link read 3.36 V: good to some 5 %, enough to tell a missing, 3.3 V or 5 V supply.
- With probe-rs 0.32 (`probe-rs run --chip STM32WLE5JC --probe 2e8a:000c`) on a Pico 2 W against an STM32WLE5:
  flashed in 1.8 s, and the defmt log read over RTT. probe-rs needs firmware 0.1.1 or later: it wants a USB device
  version of 2.20 or more from this USB ID, and the packet count under DAP Info 0xFE.
- The watchdog is on: a hung probe restarts within a second.
