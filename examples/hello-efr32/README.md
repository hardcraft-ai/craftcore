# hello-efr32

hello for an EFR32MG22 board, such as the xG22 Explorer Kit, an EFR32MG24 one, such as
the xG24 Pro Kit, or a SiMG301 one, such as the SixG301 Explorer Kit, to try craftcore with: `++blink`, `++temp` (the chip's
own temperature sensor), `++pin`, `++watch` and, on a SiMG301 and EFR32MG24, `++note` (an event into the log, `++log`), and every other line answered with "hello, ".

Build it as [fw-efr32's README](../../fw-efr32/README.md) says, install `build/hello.bin` with the console's
**Debug probe** section (the kit's J-Link: **Connect a probe**, **Write flash…**), then **Connect over USB** and pick
the J-Link's serial port, at 115200 baud.

[tests/](tests) has its suites, for the SixG301 Explorer Kit ([testing](../../testing/README.md)).
