# fw-stm32wba

craftcore for ST's STM32WBA55, as on the NUCLEO-WBA55CG.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (115200 baud, 8N1). On the board that is USART1 (TX PB12, RX PA8), the serial port of
  its own debugger, the STLINK-V3. Received bytes go into a ring from the UART's interrupt.
- The name and serial number (`++id`) from the chip's own 96-bit number, `++ver`, `++led`, `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`.
- The pins, edges, a timer, SPI, UART and PWM of [common/hal.h](../common/hal.h). No ADC yet: `craft_hal_adc()`
  answers -1.
- No update bootloader: a program goes in through the debug port (the board's own ST-LINK).

The core and the buses run at 96 MHz from PLL1 on the chip's own HSI16 oscillator, in voltage range 1; AHB5 at 32 MHz.
No crystal is needed. TrustZone stays off. The radio is not used.

## Building

```sh
cmake -S examples/hello-stm32wba -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32wba/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_wba55cg` | its name in `++fw`; another name is a board of your own |
| `CRAFT_CHIP` | `stm32wba55cg` | the only one so far |
| `CRAFT_LED` | `PB4-` | the LED's pin (LD1, blue, lights low), empty for none |
| `CRAFT_UART` | `PB12,PA8` | TX and RX pins, on one UART |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by
[fw-stm32h5/tools/pins.py](../fw-stm32h5/tools/pins.py).

To write the program with OpenOCD, use a build that knows the family (`target/stm32wbax.cfg`, in xPack OpenOCD
0.12.0-7 and later):

```sh
openocd -f interface/stlink.cfg -f target/stm32wbax.cfg -c "program build/hello.elf verify reset exit"
```

## Tested

On a NUCLEO-WBA55CG through its own ST-LINK and OpenOCD: hello written to flash (10 kB), `++id`, `++ver`, `++fw`,
`++help`, `++led` (PB4 driven low for on, read back over the debug port), `++blink`, `++watch` (100 lines in 10 s at 100 ms), `++pin` with pull-ups
and pull-downs, the pins the device keeps for itself refused, a 200-byte line echoed whole, `++rst`; the switch to the PLL read back from RCC.

Not tested: the button pressed by hand, edges, the timer, PWM, SPI, a second UART, the watchdog restarting a hung
program, running from RAM, the console's probe and its **Install on a Nucleo**.
