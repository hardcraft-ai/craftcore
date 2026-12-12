# hello for an STM32

[main.c](main.c): an STM32F042 or STM32F072 board with USB, to try craftcore with. Besides craftcore's own commands
(`++id`, `++ver`, `++led`, `++dfu`) it has `++blink`, `++temp` (the chip's own sensor, with its factory calibration),
`++vdd`, `++pin PA5 [0|1|in|up|down]` and `++watch`; any other line is answered with "hello, " and the line.

```sh
cmake -S examples/hello-stm32 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32/toolchain.cmake -DCRAFT_CHIP=stm32f072xb
ninja -C build
```

The first installation: start the board in its ROM's DFU mode (BOOT0 high while it resets or powers up), then in
the [console](https://hardcraft-ai.github.io/craftcore/) *Install a file* with `build/hello.bin`, or
`dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D build/hello.bin`. After that `++dfu` takes it there, and the
console's *Build and install* does all of it.
