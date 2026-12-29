# hello-stm32l4

hello for a board with an STM32L432 whose micro-USB or USB-C socket goes to the chip's own USB pins (PA11, PA12), to try craftcore with:
[the same program](../hello) as on every other board, with its commands. craftcore's own
`++sleep 5000` and `++sleep 5000 deep` here try its [sleep](../../common/sleep.h).

Build it as [fw-stm32l4's README](../../fw-stm32l4/README.md) says and install `build/hello.bin` with a debug probe or, on a
chip in its USB bootloader, over DFU; then open the board's serial port. The [suites](tests) need the USB cable and a J-Link.
