# hello-sam

hello for Microchip's SAM E51 and PIC32CM MC00 Curiosity Nano boards, to try craftcore with: `++blink`, `++button`, `++pin`, `++adc`,
`++watch` and, in a build with `CRAFT_LOG=ram`, `++note` (an event into the log, `++log`), and every other line answered with "hello, ".

Build it as [fw-sam's README](../../fw-sam/README.md) says, install `build/hello.bin` with the console's **Debug
probe** section (**A Curiosity Nano…**, **Connect a probe**, **Write flash…**), then **Connect over USB** and pick the
board's serial port (*nEDBG CMSIS-DAP*), at 115200 baud.

The console's **Install on a Curiosity Nano** does all of it with a hello built beforehand.
