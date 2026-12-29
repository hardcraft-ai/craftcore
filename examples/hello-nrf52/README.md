# hello for an nRF52840

[main.c](main.c): a Seeed XIAO nRF52840 (or another nRF52840 board with the Adafruit UF2 bootloader), to try
craftcore with. Besides craftcore's own commands (`++id`, `++ver`, `++led`, `++uf2`) it has `++blink`, `++temp` (the
chip's own sensor), `++vdd`, `++pin P0.13 [0|1|in|up|down]` and `++watch`; any other line is answered with
"hello, " and the line.

```sh
cmake -S examples/hello-nrf52 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-nrf52/toolchain.cmake
ninja -C build
```

The first installation: press the board's reset button twice, then in the
[console](https://hardcraft-ai.github.io/craftcore/) *Install a file* with `build/hello.uf2`, or copy it onto the
drive that appeared. After that the console's *Build and install* does it all.

`++note [N [COUNT]]` puts an event of its own into the log (`++log`).

## Tested

On a Seeed XIAO nRF52840 Sense (0.1.1), with the suites in [tests](tests): `provision.tc` (installed through the
bootloader's drive), `health.tc`, `log.tc`, and of `endurance.tc` 20 restarts, 5 faults on purpose each with the address of its
instruction in `++last`, 5 hung programs started again, 5000 lines of 48 bytes back whole, and an hour asked every
ten seconds without a missing answer or a restart. The reset button and the USB cable
pulled and put back were tried by hand: `++last` names each, and the log stays over the button and starts empty after the cable.

On an nRF5340 DK (0.1.1, the application core), with the suites whose names begin with `dk-`: `dk-provision.tc` (written
through the kit's J-Link), `dk-health.tc` with the reset pin and a debugger's reset, `dk-log.tc`, and `dk-endurance.tc`: 20 restarts, the reset pin
20 times, 5 faults and 5 hung programs, 5000 lines back whole, and an hour without a missing answer or a restart. The log starts
again after the reset pin, which takes this chip's RAM contents. Both cables pulled and put back: `++last` says power on.

On an nRF52 DK (0.1.1), with the same suites through its J-Link's serial port: `dk-provision.tc`, `dk-health.tc`,
`dk-log.tc`, and `dk-endurance.tc` with its hour, as on the nRF5340 DK. The cable pulled and put back: `++last` says
power on, and the log starts empty.
