# Testing craftcore devices

Each module (a firmware for a board) keeps its tests beside it, in `tests/`, as [TestCraft](https://github.com/hardcraft-ai/testcraft)
suites. They share one keyword library, [craftcore_device.py](craftcore_device.py): a craftcore device named by
its USB serial number, reached over USB and, once its Wi-Fi is up, over TCP, mDNS, UDP and HTTP. A board whose
serial port is its debugger's (a Nucleo's ST-LINK) is named by the debugger's serial number instead, and may be
plugged into another computer of the bench.

| Suite | Stage | What it says |
|---|---|---|
| `health.tc` | commit | every way in works once: the board does what it says it does |
| `provision.tc` | production (once out of proof of concept) | a board put into use: the released firmware installed, its settings made, and everything it can do tried |
| `endurance.tc` | nightly, burn-in | it keeps working: restart after restart, thousands of lines, an hour of watching |

| Module | Board | Suites |
|---|---|---|
| [rust/hello-pico-w](../rust/hello-pico-w/tests) | Raspberry Pi Pico W | health, provision, endurance |
| [examples/hello-stm32g0](../examples/hello-stm32g0/tests) | ST NUCLEO-G071RB | health, provision, endurance, log |
| [examples/hello-stm32l4](../examples/hello-stm32l4/tests) | a board with an STM32L432 on USB, a J-Link on its debug port | health, provision, endurance, log (not run yet) |
| [examples/hello](../examples/hello/tests) | Raspberry Pi Pico W (C), Pimoroni Tiny 2040 | health, provision, endurance, log |
| [examples/hello-nrf52](../examples/hello-nrf52/tests) | Seeed XIAO nRF52840; Nordic nRF52 DK and nRF5340 DK (the `dk-` ones) | health, provision, endurance, log |
| [examples/hello-stm32h5](../examples/hello-stm32h5/tests) | ST NUCLEO-H563ZI | health, provision, endurance; net (the build with the network) |
| [examples/hello-stm32wl3](../examples/hello-stm32wl3/tests) | ST NUCLEO-WL33CC1 | health, provision, endurance, log |
| [examples/hello-efr32](../examples/hello-efr32/tests) | Silicon Labs SixG301 Explorer Kit, xG24 Pro Kit | health, provision, endurance, log; radio154 (SixG301) |
| [examples/hello-esp32](../examples/hello-esp32/tests) | Cytron Maker ESP32, Adafruit ESP32-S3 Feather | health, provision, endurance, log |
| [examples/hello-stm32wba](../examples/hello-stm32wba/tests) | ST NUCLEO-WBA55CG | health, provision, endurance, log; radio154 (the 802.15.4 build); ble (the Bluetooth build) |
| [examples/hello-cc26x2](../examples/hello-cc26x2/tests) | Texas Instruments CC26x2R LaunchPad | health, provision, endurance, log |
| [examples/hello-max32](../examples/hello-max32/tests) | Analog Devices MAX32657EVKIT | health, provision, endurance, log |
| [examples/hello-sam](../examples/hello-sam/tests) | Microchip PIC32CM MC00 and SAM E51 Curiosity Nano | health, provision, endurance; log and power (a build with `CRAFT_LOG=ram`) |

The others follow the same shape, with tests of their own for what their board has (a radio, a sensor).

## Running

```sh
cd rust/hello-pico-w/tests
testcraft run health.tc --set serial=E66428C51F256422
testcraft run endurance.tc --stage nightly --set serial=E66428C51F256422 --set bootrom=E0C9125B0D9B
```

`serial` is the board's USB serial number, which is also the name in its `++id` and the key of its history.
`bootrom` is the USB serial number of the RP2040's boot ROM drive (BOOTSEL), which differs from the board's own:
with it, a board that ended in BOOTSEL is brought back (`picotool reboot`) and the test says why it went there, as
the board's `++last` tells. A suite needs the board to itself: close the console and anything else holding its port (the library waits
30 s for another program to leave it, and then names the process; so too at another computer, when it has
`lsof`).

A board on its debugger's serial port, here on another computer of the bench:

```sh
cd examples/hello-stm32wl3/tests
testcraft run health.tc --set probe=0026003A3433511037363934 --set host=bench-pc
```

`probe` is the debugger's USB serial number; the chip's own serial number, which names the results, comes from
`++id`. `host` is the computer the board is plugged into, empty for this one: the library runs a few lines of
Python there through ssh (key login, Python 3; pyserial is used where there is one), Linux or macOS, which carry the port's bytes over ssh's own streams.
Nothing listens on the network. A platform whose debugger is no ST-LINK brings a
`tools/reset.sh` of its own beside `flash.sh`: fw-efr32, fw-max32 and fw-nrf52 for a kit's J-Link and fw-cc26x2 for a LaunchPad's XDS110 (both on this computer only), fw-sam for a Curiosity Nano's nEDBG (its
tools run here and reach the board's computer themselves, which `CRAFT_HOST` in a script says to the library), fw-esp32 for a board
behind a USB serial chip, or an ESP32-S3 on USB itself, which is the `probe` then. Such a port stays through a restart, so `restart` takes `++up` (milliseconds since
the start) for its proof that the chip started again; `flash` writes a program with the port's own tool,
`fw-PLATFORM/tools/flash.sh`, copied to that computer for the run. fw-stm32l4's J-Link tool goes there by itself: when
Node is not on the path of an ssh command there, name it in `CRAFT_HOST_NODE`, and the `node_modules` folder that has
`usb` in `CRAFT_HOST_NODE_MODULES`.

A board that answers on its own USB port but has a debugger as well, an nRF5340 DK say, is named by `serial`, and the
debugger by `debugger`: `flash` and the resets go through it, and the port is found again after each.

A board on its own USB port, a Pico say, is reached there the same way: `serial` and `host`. `install` then runs the
updater on that computer.

A network password is never a suite's input, since inputs are kept in the report and the history:
`provision.tc` reads it from `CRAFT_WIFI_PASSWORD` in the run's environment.

## The library

Keywords return what the device said, taken apart into fields where that helps (`${w.seconds}`, `${w.states}`),
and fail with the device's own words when something is wrong. `testcraft py dev:Device describe` lists them;
`dev.py` in a module's `tests/` finds the library from there.

Only Python's standard library is used; macOS and Linux (and pyserial on a bench computer reached with ssh). The
Bluetooth keywords are the exception: their central, `craftcore_ble.py`, needs bleak (`pip install bleak`) where it
runs, on this computer (in the Python of `CRAFT_BLE_PYTHON` when that is set) or on another given as `at`, and an
adapter with Bluetooth LE there (an older one without LE has no central role: bleak says so).
`install` goes through `fw-pico/tools/update.py`, for a `.uf2` through `++uf2` and the bootloader's drive, or the port's `flash.sh` for a board on its debugger. `value`
takes the number a command answers (`++radio rssi`) for a check; `tell` sends a command that may answer nothing; `collect` sends one and keeps what comes for some seconds (frames a radio hears);
`soak` counts the restarts a device made on its own, from `++up`. `hang` stops the program on purpose (`++hang`, in C on an STM32 or a Pico) and times
the watchdog's restart, with what `++last` says after it; with `how=fault` it stops in a fault. `reset_pin` pulls the chip's reset pin low through the ST-LINK
(OpenOCD where the board is), for the restart a button makes; not every board has that line wired (a NUCLEO-WBA55CG does not answer to it). `power_cut` cuts the chip's
supply for some seconds where the debugger can (`tools/power.sh`: a Curiosity Nano on a Linux computer). `ble` reads `++ble` (state, name, bonds), and
with `until=advertising` asks again until a link the central closed has ended on the device's side too.
`ble_find` looks for the device's advertisement by that name, `ble_ask` connects and sends a line over the line
service (the first write from a computer with no bond pairs them), `ble_echo` is `echo` over one connection.

`log` lists the device's log of events (`++log`), `log_fill` writes hello's own events through it and checks what is
left, `log_cut` pulls the reset pin while they are written (`by=core`: resets the core, for a board whose ST-LINK does
not reach the pin; `reset_core` alone does that too; `ap=1` where the core is behind the chip's access port 1, as on
the STM32WBA). `ble_log` is `ble_echo` while the device writes its log as fast as it can.

Do not `record version` in a suite whose input is `version`: the recorded value takes the input's place, and the
check then compares the board with itself.

## What is not here yet

- A supply cut: it needs a hub that switches each port's power on command, and measures the current while the
  board starts (HubCraft).
- A network that goes away and comes back, by command: it needs an access point of the bench's own whose radio
  can be turned off.
- Bluetooth from the test's side: connecting and pairing need a person to accept the pairing on the computer.
