# Testing craftcore devices

Each module (a firmware for a board) keeps its tests beside it, in `tests/`, as [TestCraft](https://github.com/hardcraft-ai/testcraft)
suites. They share one keyword library, [craftcore_device.py](craftcore_device.py): a craftcore device named by
its USB serial number, reached over USB and, once its Wi-Fi is up, over TCP, mDNS, UDP and HTTP.

| Suite | Stage | What it says |
|---|---|---|
| `health.tc` | commit | every way in works once: the board does what it says it does |
| `provision.tc` | production | a board put into use: the released firmware installed, its settings made, and everything it can do tried |
| `endurance.tc` | nightly, burn-in | it keeps working: restart after restart, thousands of lines, an hour of watching |

The first module with all three is [rust/hello-pico-w](../rust/hello-pico-w/tests). The others follow the same
shape, with tests of their own for what their board has (a radio, a sensor).

## Running

```sh
cd rust/hello-pico-w/tests
testcraft run health.tc --set serial=E66428C51F256422
testcraft run endurance.tc --stage nightly --set serial=E66428C51F256422 --set bootrom=E0C9125B0D9B
```

`serial` is the board's USB serial number, which is also the name in its `++id` and the key of its history.
`bootrom` is the USB serial number of the RP2040's boot ROM drive (BOOTSEL), which differs from the board's own:
with it, a board that ended in BOOTSEL is brought back (`picotool reboot`) and the test says why it went there, as
the board's `++last` tells. A suite needs the board to itself: close the console and anything else holding its port.

A network password is never a suite's input, since inputs are kept in the report and the history:
`provision.tc` reads it from `CRAFT_WIFI_PASSWORD` in the run's environment.

## The library

Keywords return what the device said, taken apart into fields where that helps (`${w.seconds}`, `${w.states}`),
and fail with the device's own words when something is wrong. `testcraft py dev:Device describe` lists them;
`dev.py` in a module's `tests/` finds the library from there.

Only Python's standard library is used; macOS and Linux. `install` goes through `fw-pico/tools/update.py`.

## What is not here yet

- A supply cut: it needs a hub that switches each port's power on command, and measures the current while the
  board starts (HubCraft).
- A network that goes away and comes back, by command: it needs an access point of the bench's own whose radio
  can be turned off.
- Bluetooth from the test's side: connecting and pairing need a person to accept the pairing on the computer.
