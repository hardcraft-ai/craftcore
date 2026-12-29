# hello: a board to try

The smallest device built on craftcore. [main.c](main.c) is one program for every board: the chips' differences are in
[common/hal.h](../../common/hal.h) and in the build. The folders `hello-*` beside this one build the same file for the
other chips and hold their tests; this one builds it for a Raspberry Pi Pico, to be tried from a browser with nothing
installed:

1. Hold BOOTSEL on a Raspberry Pi Pico and plug it in; a drive appears.
2. Drop the `.uf2` for the board on it (from [the console](https://hardcraft-ai.github.io/craftcore/), or built here).
3. Open the console in Chrome or Edge, press **Connect USB** and type.

| command | what it does |
| --- | --- |
| `++hello` | says `GREETING`, the first line of [main.c](main.c): something to change |
| `++blink [ms]` | blinks the LED every ms milliseconds; `0` stops |
| `++temp` | the chip's own temperature in °C (a few degrees above the room: the chip warms itself) |
| `++vdd` | the supply voltage, on the chips that measure it (a Pico does not) |
| `++button` | the board's button, 1 while pressed, on the boards whose button is known (`CRAFT_BUTTON` in the build) |
| `++pin PIN [0\|1\|in\|up\|down]` | sets a pin high or low, or makes it an input with a pull; alone, reads it |
| `++adc PIN` | the voltage of a pin with an analog input, in millivolts; on a Pico GP26 to GP28 |
| `++watch [ms]` | a line of what the board measures (`temp 24.6`, `button 0`) every ms milliseconds, until `++watch 0` |
| `++note [N [COUNT]]` | an event of its own into the log (`++log`), or COUNT of them numbered from N |
| any other line | is answered with `GREETING` and the line |

A pin goes by the chip's own name for it: `GP15` on a Pico, `PA5` on an STM32, `P0.13` on an nRF52, `DIO7`, `GPIO5`.
What a board does not have, it says.

And what every craftcore device has: `++id`, `++ver`, `++led`, `++fw`, `++up`, `++rst`, `++help`; on a Pico `++bootsel`, which restarts it into its drive for the
next `.uf2`; on a Pico W and Pico 2 W
also `++wifi` and Bluetooth (the console's **Bluetooth** button).

`++last` says why the board started: power on, the RUN pin, a restart that was asked for (`++rst`, an update, `picotool
reboot`), the watchdog, or a fault with the address of the instruction. `++hang [fault]` stops the program on purpose, to
see the watchdog bring it back in 5 s; not over TCP.

`++log` lists what happened to the board over its restarts: each start with its cause, new versions, and events of the
program's own. It is in the flash, 510 entries, and stays over a power cut and an update. `++log 40` lists from entry 40 on, `++log clear` empties
it. How it works: [the log of events](../../fw-stm32g0/README.md#the-log-of-events). `-DCRAFT_LOG=OFF` leaves it out.

GP23, GP24, GP25 and GP29 run the board itself (power, USB sensing, LED, radio) and are only read. A Pimoroni
Tiny 2040 brings out GP0..GP7 and GP26..GP29, its LEDs are on GP18 (red), GP19 (green, the one `++led` and
`++blink` use) and GP20 (blue), lit by a low pin, and its button on GP23 is only read. On a Pico 2 an
input with a pull-down may still read 1: the RP2350's input pads can hold a pin high against a weak pull-down (an
erratum of the chip); use an external resistor of 10 kΩ or less to ground, or a pull-up.

## Building

```sh
cmake -S examples/hello -B build -G Ninja -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico   # pico_w, pico2, pico2_w, pimoroni_tiny2040_2mb
ninja -C build
```

`hello-full.uf2` is the first installation: the update bootloader and the program. After that the console updates it
over USB or Bluetooth from `hello.fw`.

To make it your own device, copy `main.c` and `CMakeLists.txt`, give the device its name, and fetch craftcore as its
[README](../../README.md#using-it) shows.

## Tested

On a Raspberry Pi Pico W (0.1.0), with the suites in [tests](tests): `provision.tc` (installed over `++fw`), `health.tc`,
and of `endurance.tc` 20 restarts (back in 1.4 s), 5 faults on purpose each with the address of its instruction in
`++last`, 5 hung programs started again (5.2 s after `++hang`), 5000 lines of 48 bytes back whole, and an
hour asked every ten seconds without a missing answer or a restart. `picotool reboot -f` restarts the running program.

With the log (0.1.1), on a Pico W and on a Pico: the same suites but for the hour, and `log.tc` (a restart, the
watchdog, a fault, repeated starts, 1200 events through its two sectors). On the Pico W the USB cable was pulled and
put back: the log was all there, with `power on` after it.

On a Pimoroni Tiny 2040 (0.1.1), plugged into another computer: all four suites, the hour too. Back 0.5 to 0.7 s after a
restart, 5.5 to 5.7 s after a fault or a hang. Its USB cable was pulled and put back: the log was all there, with
`power on` after it.

`++last` and the log are built for a Pico 2, not run there. Not yet seen: the RUN pin.
