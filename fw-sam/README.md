# fw-sam

craftcore for Microchip's SAM E51 and PIC32CM MC, as on the SAM E51 Curiosity Nano (EV76S68A) and the PIC32CM MC00
Curiosity Nano (EV10N93A).

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (115200 baud, 8N1). On the board that is the serial port of its own debugger, the nEDBG:
  the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring from the UART's
  interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's own 128-bit serial number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in four seconds.
- `++last`: what started the chip (the watchdog, a software reset, power on, a dip of the supply, the reset pin); after
  a fault, the address of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang`
  stops the program on purpose, `++hang fault` in a fault.
- The pins, edges, a timer, I2C, SPI, UART, ADC and PWM of [common/hal.h](../common/hal.h), and
  [modules](../tools/mod) loaded into the running program.
- **Install on a Curiosity Nano** in the console writes hello and connects to it.
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section writes the
  `.bin` at the start of the flash, or the `.hex`: choose **A Curiosity Nano…** in its list of probes, then
  *nEDBG CMSIS-DAP* in the browser's. From the command line, `CRAFT_HOST=bench-pc node fw-sam/tools/nedbg.mjs PROBE
  flash build/hello.hex` does the same for a board on another computer, and without `CRAFT_HOST` for one on this (`info`, `reset pin` and, on Linux, `power` too).

A SAM E51's core runs at 120 MHz from a PLL on the chip's own 48 MHz oscillator, its parts at 48 MHz; a PIC32CM MC runs
at 48 MHz altogether. No crystal is needed.

## Building

```sh
cmake -S examples/hello-sam -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-sam/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex; for the other board -DCRAFT_BOARD=pic32cm_cnano
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `same51_cnano` | or `pic32cm_cnano`; its name in `++fw`. Another name is a board of your own: say the rest |
| `CRAFT_CHIP` | the board's | `same51j20a` or `pic32cm1216mc00032` |
| `CRAFT_LED` | the board's, `PA14` or `PA23-` | the LED's pin, `PA14-` for one that lights low, empty for none |
| `CRAFT_BUTTON` | the board's, `PA15-` or `PA22-` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_UART` | the board's, `PB16,PB17` or `PA00,PA01` | TX and RX pins, on one SERCOM, TX on its pad 0 |
| `CRAFT_LOG` | `off` | `ram`: the newest 8 starts and events ([common/log.h](../common/log.h)), listed by `++log`; over a restart, not a power cut |

The build fetches Arm's CMSIS core headers and the chip's device pack from Microchip, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from the pack's names by [tools/pins.py](tools/pins.py).

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM, to try a change without writing the flash
([common/ramrun.cmake](../common/ramrun.cmake); the IDE's **Run in RAM** does all of it).

## Tested

On a SAM E51 Curiosity Nano, through its own nEDBG with the console's code: the program written to flash (12 kB in
2.7 s, 200 kB in 42 s: the nEDBG is a HID device, which is slow), again with only the changed blocks, and run from RAM;
built by the browser's compiler too. Its commands over the serial port, the LED; inputs with pull-ups and pull-downs,
the timer, PWM from 50 Hz to 100 kHz, the ADC against the chip's own DAC (within 1 % of full scale), a UART looped back
at 9600 to 3 000 000 baud, SPI looped back to 12 MHz and its four modes, a module loaded and taken out, the watchdog
restarting a core left in a loop and one stopped by a fault.

The same on a PIC32CM MC00 Curiosity Nano: 19 kB written in 8 s; PWM measured to 38 kHz; the ADC against the pin driven
low and high, and the chip's core supply; the button.

The suites of [examples/hello-sam](../examples/hello-sam/tests) on both boards: provisioning, health,
endurance with its hour (no answer missing, no restart nobody asked for) and, with `CRAFT_LOG=ram`, the log and cuts of
the supply, 20 of them one after another. `++last` tells `++rst`, the reset pin, the watchdog, a fault and a cut of the supply apart; the
RAM keeps the log through every one of them but the last, after which it begins again.

Not tested: I2C and SPI with a device, the SAM E51 board's button, ADC1, the low-power modes.
