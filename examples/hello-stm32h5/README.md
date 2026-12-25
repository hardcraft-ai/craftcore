# hello-stm32h5

hello for ST's NUCLEO-H563ZI, to try craftcore with: `++blink`, `++button`, `++pin`, `++adc` and `++watch`, and every
other line answered with "hello, ".

Build it as [fw-stm32h5's README](../../fw-stm32h5/README.md) says, install `build/hello.bin` with the console's **Debug
probe** section (**Connect a probe**, *STLINK-V3*, **Write flash…**) or copy it to the board's drive, then **Connect over
USB** and pick the board's serial port (*STLINK-V3* too), at 115200 baud.

The console's **Install on a Nucleo** does all of it with a hello built beforehand.

`++last` says why the board started, and where the program was when it ended in a fault. [tests](tests) has its
TestCraft suites.
