# Modules: drivers and applications loaded into a running program

After Linux's `insmod` and `rmmod`: the program on the chip (the kernel) stays, and what changes is loaded beside it.
A new version of a driver is in use in a second, with nothing else restarted.

```sh
python3 tools/mod/insmod.py PORT adxl367.cmod sda=P0.2 scl=P0.3      # loaded adxl367 0.2.0 at 30030260, 908 bytes
python3 tools/mod/insmod.py PORT tilt.cmod
python3 tools/mod/insmod.py PORT -l                                  # ++lsmod: what is loaded, who uses whom
python3 tools/mod/insmod.py PORT -r adxl367                          # error: adxl367 is in use by tilt
```

- **A module is plain C** that ends in `CRAFT_MODULE(name, version, .init = …, .exit = …, .command = …, .poll = …,
  .exports = …)`: see [common/mod.h](../../common/mod.h), and [examples/modules](../../examples/modules).
- **Functions are found by name** when the module is loaded: craftcore's, part of the C library, and those other modules
  export. A name nobody has is refused by that name. Functions only, not variables.
- **Dependencies are the calls.** A module whose functions another one calls stays until that one is gone.
- **The hardware is the same everywhere**: pins, their edges, timers, I2C, SPI, a UART, analog inputs and PWM by [common/hal.h](../../common/hal.h), on every
  chip craftcore runs on. Two drivers that name the same two pins share the I2C bus. What a module took (pins, buses,
  interrupts) is free again when it is taken out.
- **Neither the board nor the chip is in the module.** Pins and addresses are arguments, so one file serves every chip with
  the same kind of processor: built for an STM32F072 it loads on a Raspberry Pi Pico, built for a CC2652 on a MAX32657.
- **Compiled in instead**: without `CRAFT_LOADABLE` the same source gives `craft_module_<name>`, for the list
  `craft_modules_init()` takes. For a chip with too little RAM for a loader.
- Modules run in RAM: a restart, the watchdog's too, comes back to the program without them. Those in the store stay there.
- **One of each name is in use.** Loading another version takes the old one out first, and starts the new one with the
  same arguments if none are given. One that others use stays: take them out before it.

## The store: versions side by side

On a chip whose flash has a store (the Pico family so far), module files are kept in the device, several versions of each:

```sh
insmod.py PORT -s sht40.cmod factory      # stored sht40 0.1.0 as factory, 1796 bytes: nothing that runs changes
insmod.py PORT -s new/sht40.cmod dev      # another beside it; without a label it goes by its version number
insmod.py PORT sht40 dev                  # loaded sht40 0.2.0 at 200017c0, …, instead of 0.1.0
insmod.py PORT sht40 factory              # and back, with the same pins as before
insmod.py PORT sht40                      # the latest: the highest version number (not factory or dev)
insmod.py PORT -d sht40 dev               # away from the store
```

A file stored under a label that is taken replaces the one there, once it is whole: a broken cable or a lost supply leaves
the old one. A Pico has 48 kB for this, a board with more than 2 MB of flash 256 kB; each file takes whole 4 kB sectors.
A firmware update leaves the store alone.

## The app

An application is a module too. One is *the app*, and it can be stopped without touching the program under it:

```sh
insmod.py PORT -a thermostat dev target=21      # ++start: the app, from the store, instead of the one that runs
insmod.py PORT -x                               # ++stop
insmod.py PORT sht40 dev                        # now nothing uses the driver, and it can be changed
insmod.py PORT -a thermostat
```

While an app runs the program still answers, for an app works in short turns from `poll`. An app that never returns
from one is ended by the watchdog (5 s on a Pico): the device restarts without it. Nothing is started by itself
after a restart.

In CMake, after `craft_firmware(mydevice …)`: `craft_modules(mydevice)` puts the loader in, `craft_module(mydevice NAME
file.c)` builds `NAME.cmod` with the same options.

## The file

`craftmod.py` compiles, links to address 0 and writes a header (kind of processor, sizes, a CRC-32), the image, the
places in it that hold an address, and the names of the functions it calls. The loader adds the base to the addresses,
so the code runs as fast as any other, on a Cortex-M0 too. A call out of the module goes through a short jump that the
loader fills in.

## What it does not do yet

- Interrupts of its own, other than a pin's edges: a module works from `poll`, its commands and `craft_pin_watch()`.
- The chip's own I2C part: I2C is made of pins, at some 100 kHz. Which pins have an analog input, PWM, the UART and the
  fast SPI on each chip: the `NOTES.md` of its `fw-*` folder.
- A store on the other chips: `fw-pico/src/store.c` is what one takes. Starting an app by itself after a restart.
- Signatures. Modules are taken only from a trusted link (USB, the probe's serial port), not over the network; the
  CRC finds damage, not intent. A module can do anything the program can: there is no protection between them.

## The module "pins"

`examples/modules` has drivers for an accelerometer, and `pins`, which gives the board's pins to the line protocol:
for trying wiring and the parts on it before there is a driver.

```
++pin P0.13 up                 an input with a pull-up (0, 1, in, up, down); alone: what it reads
++edges P0.13 up               counts its edges from now on; ++edges P0.13: how many so far
++i2c P0.2 P0.3                the addresses that answer on these two pins (SDA, SCL)
++i2c P0.2 P0.3 53 00 3        writes 00 to the device 53, reads 3 bytes
++spi GP18 GP19 GP16 GP17 9f000000     sends the bytes, shows what came back (clock, out, in, select)
```

Tried on boards: MAX32657 (with a sensor on I2C), CC2652R, EFR32BG22 (the EFR32MG22's build), EFR32MG24, SiMG301, nRF52832 (compiled in) and the Raspberry Pi Pico; built
only for the nRF52840, nRF5340, STM32F0 and Pico 2.
