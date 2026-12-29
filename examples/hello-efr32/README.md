# hello-efr32

hello for boards with an EFR32MG22 (the xG22 Explorer Kit), an EFR32MG24 (the xG24 Pro Kit) or a SiMG301 (the SixG301 Explorer Kit), to try craftcore with:
[the same program](../hello) as on every other board, with its commands.

Build it as [fw-efr32's README](../../fw-efr32/README.md) says, install `build/hello.bin` with the console's
**Debug probe** section (the kit's J-Link: **Connect a probe**, **Write flash…**), then **Connect over USB** and pick
the J-Link's serial port, at 115200 baud.

[tests/](tests) has its suites, for the SixG301 Explorer Kit ([testing](../../testing/README.md)).
