# hello-cc26x2

hello for TI's CC26x2R LaunchPad, to try craftcore with: `++blink`, `++temp` (the chip's own temperature sensor),
`++vdd` (its supply), `++pin`, `++watch` and `++note` (an event into the log, `++log`), and every other line answered with "hello, ". craftcore
adds `++radio`, an IEEE 802.15.4 (Thread, Zigbee) sniffer.

Build it as [fw-cc26x2's README](../../fw-cc26x2/README.md) says, install `build/hello.hex` with the console's
**Debug probe** section (the LaunchPad's XDS110: **Connect a probe**, **Write flash…**), then **Connect over USB** and
pick the XDS110's first serial port, at 115200 baud.
