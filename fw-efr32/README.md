# fw-efr32

craftcore for Silicon Labs EFR32 Series 2 chips: the EFR32MG22 so far, as on the xG22 Explorer Kit.

## What a device gets

- The line protocol on a UART (EUART0, 115200 baud, 8N1). On a Silicon Labs kit that is the serial port of the kit's
  own J-Link: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring
  from the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's EUI-64, `++ver`, `++led`, `++rst`, `++help`.
- The WDOG0 watchdog, from the 1 kHz ULFRCO, fed in `craft_poll()`: a device that stops calling it restarts within
  about four seconds. It stops while a debugger holds the core.
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section, with the
  kit's own J-Link (or any J-Link or CMSIS-DAP probe on the SWD pins), writes the `.bin` at address 0, or the `.hex`,
  page by page, leaving pages that already hold it.

The chip runs from its own oscillators as a restart leaves them (the core on the 20 MHz FSRCO, the peripherals on the
19 MHz HFRCO), so no crystal is needed. The radio is not used.

## Building

```sh
cmake -S examples/hello-efr32 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-efr32/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_CHIP` | `efr32mg22e224f512im40` | the part; flash size from its number |
| `CRAFT_LED` | `PA4` | the LED's pin, `PA4-` for one that lights low, empty for none |
| `CRAFT_UART` | `PA5,PA6` | TX and RX pins of the UART |
| `CRAFT_BOARD` | `efr32mg22` | the board's name in `++fw` and `++id` |

The defaults are the xG22 Explorer Kit's: LED0 on PA4, the J-Link's serial port on PA5 (TX) and PA6 (RX).

The build fetches Arm's CMSIS core headers and Silicon Labs' device headers for the EFR32MG22 (one folder of their
Simplicity SDK, file by file, each checked against its SHA-256); see NOTICE.

## Tested

On an xG22 Explorer Kit (EFR32MG22E224F512IM40): installed with the console's debug probe code through the kit's
J-Link (8 kB in 0.8 s), `++ver`, `++id`, `++temp`, `++pin`, `++watch`, `++led` and `++rst` over the kit's serial
port, and the watchdog restarting a core left in a loop.
