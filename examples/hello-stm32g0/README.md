# hello-stm32g0

hello for ST's NUCLEO-G071RB, to try craftcore with:
[the same program](../hello) as on every other board, with its commands.

Build it as [fw-stm32g0's README](../../fw-stm32g0/README.md) says, install `build/hello.bin` with the console's **Debug
probe** section (**Connect a probe**, *STM32 STLink*, **Write flash…**) or copy it to the board's drive, then **Connect over
USB** and pick the board's serial port (*STM32 STLink* too), at 115200 baud.

The console's **Install on a Nucleo** does all of it with a hello built beforehand.
