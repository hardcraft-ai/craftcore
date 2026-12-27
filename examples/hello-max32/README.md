# hello-max32

hello for Analog Devices' MAX32657EVKIT, to try craftcore with: `++blink`, `++button`, `++pin`, `++flash` (the chip's
flash, blank parts told apart), `++watch` and `++note` (an event into the log, `++log`), and every other line answered with
"hello, ".

Build it as [fw-max32's README](../../fw-max32/README.md) says, install `build/hello.bin` with the console's **Debug
probe** section (the kit's J-Link: **Connect a probe**, **Write flash…**), then **Connect over USB** and pick the
J-Link's serial port, at 115200 baud.
