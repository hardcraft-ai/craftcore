# fw-stm32wl3

craftcore for ST's STM32WL33, as on the NUCLEO-WL33CC1: a Cortex-M0+ at 64 MHz with 256 kB of flash, 32 kB of RAM
and a sub-GHz radio.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on USART1 (115200 baud, 8N1). On the board that is the serial port of its own debugger, the
  ST-LINK/V3 (its first port). Received bytes go into a ring from the UART's interrupt.
- The name and serial number (`++id`) from the chip's own 64-bit number, `++ver`, `++led`, `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in some four seconds.
- The pins, edges, a timer, SPI, UART and PWM of [common/hal.h](../common/hal.h). No ADC yet, and the radio is not
  used yet.
- No update bootloader: a program goes in through the debug port, at the start of the flash (0x10040000).

The core and its parts run at 64 MHz from the chip's own oscillator; no crystal is needed until the radio is used.

## Building

```sh
cmake -S examples/hello-stm32wl3 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32wl3/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_wl33cc1` | its name in `++fw`; another name is a board of your own: say the rest |
| `CRAFT_CHIP` | `stm32wl33cc` | the only one so far |
| `CRAFT_LED` | `PB4-` | the LED's pin, `-` for one that lights low, empty for none |
| `CRAFT_UART` | `PA1,PA15` | TX and RX pins of USART1 |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by
[fw-stm32h5/tools/pins.py](../fw-stm32h5/tools/pins.py).

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM at 0x20000100, to try a change without writing the
flash ([common/ramrun.cmake](../common/ramrun.cmake)).

## Tested

On a NUCLEO-WL33CC1 through its own ST-LINK/V3 and OpenOCD: hello run from RAM and written to flash (9 to 17 kB in a
few seconds through the flash's command registers), starting from the flash after a reset. hello's commands over the
serial port; inputs with pull-ups and pull-downs on both ports, the board's three buttons, edges on both ports, the
timer at 1 and 10 kHz, PWM from 50 Hz to 100 kHz on TIM2 (one frequency for all its pins), 0 and 100 percent, SPI1
and SPI3 from 1 to 32 MHz, an I2C scan, the watchdog restarting a core left in a loop and one stopped by a fault, and
the reason for the last reset.

Not tested yet: the LED seen lit, SPI and I2C with a device, a UART other than the console's, a module, the ADC (not
written yet), the radio, the low-power modes.
