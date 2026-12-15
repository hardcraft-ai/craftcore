# Modules: drivers and applications loaded into a running program

After Linux's `insmod` and `rmmod`: the program on the chip (the kernel) stays, and what changes is loaded beside it.
A new version of a driver is in use in a second, with nothing else restarted.

```sh
python3 tools/mod/insmod.py PORT i2c_gpio.cmod sda=P0.2 scl=P0.3     # loaded i2c_gpio 0.1.0 at 30030260, 928 bytes
python3 tools/mod/insmod.py PORT sensor.cmod
python3 tools/mod/insmod.py PORT -l                                  # ++lsmod: what is loaded, who uses whom
python3 tools/mod/insmod.py PORT -r i2c_gpio                         # error: i2c_gpio is in use by sensor
```

- **A module is plain C** that ends in `CRAFT_MODULE(name, version, .init = …, .exit = …, .command = …, .poll = …,
  .exports = …)`: see [common/mod.h](../../common/mod.h), and [examples/modules-max32](../../examples/modules-max32).
- **Functions are found by name** when the module is loaded: craftcore's, part of the C library, and those other modules
  export. A name nobody has is refused by that name. Functions only, not variables.
- **Dependencies are the calls.** A module whose functions another one calls stays until that one is gone.
- **The board is not in the module.** Pins and addresses are arguments, so the same file serves every board with the
  same processor.
- **Compiled in instead**: without `CRAFT_LOADABLE` the same source gives `craft_module_<name>`, for the list
  `craft_modules_init()` takes. For a chip with too little RAM for a loader.
- Modules live in RAM: a restart, the watchdog's too, comes back to the program without them.

In CMake, after `craft_firmware(mydevice …)`: `craft_modules(mydevice)` puts the loader in, `craft_module(mydevice NAME
file.c)` builds `NAME.cmod` with the same options.

## The file

`craftmod.py` compiles, links to address 0 and writes a header (kind of processor, sizes, a CRC-32), the image, the
places in it that hold an address, and the names of the functions it calls. The loader adds the base to the addresses,
so the code runs as fast as any other, on a Cortex-M0 too. A call out of the module goes through a short jump that the
loader fills in.

## What it does not do yet

- Interrupts: a module works from `poll` and its commands.
- Keeping modules in the flash, and starting them from there.
- Signatures. Modules are taken only from a trusted link (USB, the probe's serial port), not over the network; the
  CRC finds damage, not intent. A module can do anything the program can: there is no protection between them.

Tried on the MAX32657 only. `i2c_gpio` is checked as far as the bus's pins; `adxl367` is not yet tried on a sensor.
