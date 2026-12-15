# fw-cc26x2

craftcore for Texas Instruments' CC26x2 chips: the CC2652R so far, as on the CC26x2R LaunchPad.

## What a device gets

- The line protocol on a UART (UART0, 115200 baud, 8N1). On a LaunchPad that is the first of the two serial ports of
  its XDS110: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring
  from the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's IEEE 802.15.4 address, `++ver`, `++led`, `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts within four seconds. It stops while a
  debugger holds the core.
- The chip's configuration (CCFG) at the end of the flash, with the debug port open and the ROM's serial boot loader
  off.
- No update bootloader: a program goes in through the debug port, over JTAG. The console's **Debug probe** section,
  with the LaunchPad's own XDS110, writes the `.hex`.

The core runs at 48 MHz from the chip's own oscillator. The radio is not used yet.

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

The defaults are the LaunchPad's: the green LED on DIO7 (the red one is on DIO6), the XDS110's serial port on DIO3
(TX) and DIO2 (RX). The buttons are on DIO13 and DIO14. Each LED is joined to its pin by a jumper on the
board: without it the LED stays dark.

The build fetches Arm's CMSIS core headers, and the register headers and start-up trims of TI's driver library, file by
file, each checked against its SHA-256; see NOTICE.

## Tested

On a CC26x2R LaunchPad (CC2652R): installed with the console's debug probe code through the board's XDS110 (16 kB in
1.1 s), `++ver`, `++id`, `++temp`, `++vdd`, `++pin`, `++watch`, `++led` and `++rst` (with JTAG on and off) over its
serial port, and the watchdog restarting a core left in a loop. Built and written from the IDE in Chrome.
