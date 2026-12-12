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
