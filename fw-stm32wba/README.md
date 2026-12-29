# fw-stm32wba

craftcore for ST's STM32WBA55, as on the NUCLEO-WBA55CG.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (115200 baud, 8N1). On the board that is USART1 (TX PB12, RX PA8), the serial port of
  its own debugger, the STLINK-V3. Received bytes go into a ring from the UART's interrupt.
- The name and serial number (`++id`) from the chip's own 96-bit number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a program that stops calling it for 4 s is started again. `++last` says what
  started the chip (the watchdog, a software reset, the reset pin, power on), from the reset flags; `++hang` stops
  the program on purpose, for a test of the watchdog (over the serial port or an encrypted link only).
  After a fault `++last` gives the address of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS`
  names the line); `++hang fault` faults on purpose.
- A log of events that outlives restarts, power cuts and a new program: `++log` ([below](#the-log-of-events)).
- The pins, edges, a timer, SPI, UART, PWM and the ADC of [common/hal.h](../common/hal.h). The ADC is ADC4, in
  millivolts against the chip's own reference: PA0, PA1, PA2, PA5, PA6, PA7 and PB9 (PA8, its eighth input, is the
  board's serial port).
- No update bootloader: a program goes in through the debug port (the board's own ST-LINK).
- With `-DCRAFT_RADIO154=ON`, `++radio`: IEEE 802.15.4 at 2.4 GHz, the radio under Thread and Zigbee, as on the other
  boards with it ([common/ieee154.h](../common/ieee154.h)): channel, listening (every frame, described), sending, power
  from -20 to 10 dBm, the energy scan (-100 to -60 dBm: NOTES.md). The radio's registers are not documented; ST's link
  layer library drives it. The build fetches it, with the few ST sources around it, under ST's licence (SLA0044: for
  ST's chips only); it is not part of craftcore, so the option is off until you turn it on. It adds about 50 kB of flash
  and 11 kB of RAM.
- With `-DCRAFT_BLE=ON`, Bluetooth LE: the line service every Hardcraft adapter has (service `B72B0001-…`, a line
  written to `…0002`, the replies notified on `…0003`, a status line to read on `…0005`), so that the console finds it
  and uses it as it does the others. The command takes only an encrypted link, and pairing is LE Secure Connections
  alone, "just works": the key comes from P-256 Diffie-Hellman, worked out on the chip's PKA. The bonds are kept in the
  flash's last page (8 kB), so a peer that paired once encrypts again without pairing; `++ble` tells the state, `++ble
  forget` forgets every peer. ST's host stack and link layer libraries do the work, fetched by the build like the
  radio's (ST's licence). It adds about 140 kB of flash and 30 kB of RAM, and starts the radio's clocks at boot. Not
  with `CRAFT_RADIO154` in the same build yet.

The core and the buses run at 96 MHz from PLL1 on the chip's own HSI16 oscillator, in voltage range 1; AHB5 at 32 MHz.
No crystal is needed, except for the radio: it starts the 32 MHz crystal and the 32.768 kHz one (or the chip's own
LSI for its sleep timer) at the first `++radio`, or at boot with Bluetooth. TrustZone stays off.

## The log of events

`++log` lists what happened to the device, the newest 20 entries: each start with its cause, a new version of the
program, and the device's own events (`craft_log()` in [common/log.h](../common/log.h)). `++log 40` gives everything from entry 40 on,
`++log clear` empties it (over a trusted link only). How it works and what a listing looks like:
[fw-stm32g0](../fw-stm32g0/README.md#the-log-of-events). Where it is (`CRAFT_LOG`):

| | Keeps over | Costs |
| --- | --- | --- |
| `flash` | restarts, power cuts, a new program | 16 kB of flash (two pages, 1022 entries), 3.6 kB of program |
| `ram` | restarts, not power cuts | the newest 8 entries in 172 bytes of RAM, 2.4 kB of program |
| `off` | | nothing: `++log` says there is none |

The two pages are the ones before the flash's last, which keeps the Bluetooth bonds, in every build: the log stays when a
program with Bluetooth takes the place of one without. The core stands still while an entry is written and, once in 511
entries, while a page is erased.

## Building

```sh
cmake -S examples/hello-stm32wba -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32wba/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_wba55cg` | its name in `++fw`; another name is a board of your own |
| `CRAFT_CHIP` | `stm32wba55cg` | the only one so far |
| `CRAFT_LED` | `PB4-` | the LED's pin (LD1, blue, lights low), empty for none |
| `CRAFT_BUTTON` | `PC13-` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_LOG` | `flash` | where the log of events is: `flash`, `ram` or `off` |
| `CRAFT_UART` | `PB12,PA8` | TX and RX pins, on one UART |
| `CRAFT_RADIO154` | `OFF` | `++radio`, with ST's link layer library (ST's licence) |
| `CRAFT_BLE` | `OFF` | Bluetooth LE and `++ble`, with ST's host stack and link layer libraries (ST's licence) |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by
[fw-stm32h5/tools/pins.py](../fw-stm32h5/tools/pins.py).

To write the program with OpenOCD, use a build that knows the family (`target/stm32wbax.cfg`, in xPack OpenOCD
0.12.0-7 and later):

```sh
openocd -f interface/stlink.cfg -f target/stm32wbax.cfg -c "program build/hello.elf verify reset exit"
```

[tools/flash.sh](tools/flash.sh) does the same and finds such an OpenOCD by itself: `sh tools/flash.sh build/hello.elf
[PROBE]`, PROBE the ST-LINK's serial number when more than one is plugged in.

## Tests

[examples/hello-stm32wba/tests](../examples/hello-stm32wba/tests) has the TestCraft suites for hello on the
board: `health.tc` (commit), `provision.tc` (a board put into use: the released program written and read back,
then everything tried once) and `endurance.tc` (nightly). The board is named by its ST-LINK's serial number, and
may be plugged into another computer of the bench (`host`); see [testing](../testing/README.md). They try the
build without a radio; `radio154.tc` the build with `CRAFT_RADIO154=ON`, next to a network on a channel given;
`ble.tc` the build with `CRAFT_BLE=ON`, from a computer with Bluetooth LE and bleak (`central`).

## Tested

On a NUCLEO-WBA55CG through its own ST-LINK and OpenOCD: hello written to flash (10 kB), `++id`, `++ver`, `++fw`,
`++help`, `++led` (PB4 driven low for on, read back over the debug port), `++blink`, `++watch` (100 lines in 10 s at 100 ms), `++pin` with pull-ups
and pull-downs, the pins the device keeps for itself refused, a 200-byte line echoed whole, `++rst`; the switch to the PLL read back from RCC.
The ADC: in a build made for it, the internal reference read through the whole path 1211 mV and the core's supply
1215 mV (1.2 V in range 1); `++adc` on the free inputs of the board 24 to 53 mV, 0 after a pull-down.

With the radio, on Thread's channel 25 next to a Thread network: a beacon request sent, and the network's three routers
answering with beacons (-48 to -85 dBm), with the network's data, MAC commands and acknowledgements heard and
described; 100 frames of 110 bytes sent one after another, all reported sent; at 10 dBm a peak of 31 dB over the noise
on 2474-2476 MHz in a HackRF's sweep. The energy scan: the quietest channel where a HackRF sweep found it (20),
levels that match the RSSI of the frames heard, listening going on after it.

With Bluetooth, from a Mac (Core Bluetooth): the board found by its service at -34 dBm, its short name in the
advertisement; connected, the status read, the first write paired it (LE Secure Connections, the PKA's key and
Diffie-Hellman key) and `++id` came back as a notification; `++help` in several notifications, MTU 247; the bond kept
over `++rst`, the next connection encrypted without pairing again; `++ble forget` leaving none (the Mac then refuses
to connect until its own record of the board is removed, as it does with any device that forgot it).

With the suites (0.1.1, the build without a radio, through an ST-LINK on another computer reached with ssh):
`provision.tc` 4 of 4 (written and verified in 2 s, answering 0.8 s after); `health.tc` 5 of 5; of `endurance.tc`,
100 restarts each answering again with `++up` at 18 to 151 ms, 5000 lines of 48 bytes back whole (median 14 ms,
slowest 112 ms through ssh), and an hour of `++id` and `++up` every ten seconds: 349 rounds, every one answered,
no restart of its own. With the radio build, `radio154.tc` 34 of 34 on Thread's channel 25: the energy scan,
the network's frames heard (6 in 10 s), its routers answering a beacon request, 20 frames sent, and the radio
starting again after each of 10 restarts. With the Bluetooth build, `ble.tc` 26 of 26, its central a Mac a metre
or two away with a bond kept from before: found at -49 dBm in under a second, connected in about 1 s, `++id`
answered 63 ms after the write, MTU 251, the link encrypted; 2000 lines of 48 bytes back whole over one connection
(median 60 ms, slowest 121 ms), 20 connections one after another, and the bond kept over a restart.

The watchdog (0.1.1 with `++hang`): `health.tc`'s `++last` after `++rst` a software reset; of `endurance.tc`, a
hung program started again by the watchdog 5 times out of 5, each 3.98 s after `++hang`, `++last` saying so; and in
`ble.tc` Bluetooth back after it, the bond kept (27 of 27).

Faults (the build with Bluetooth): one on purpose, 5 times, each time the address of the faulting instruction in
`++last`, and after the next hang no fault; the watchdog again 5 times, 3.98 s after `++hang`; `ble.tc` 27 of 27. The
reset button: `++last` says the pin. After its USB is plugged in it says a software reset, not power on (NOTES.md).

The log of events (0.1.2): `log.tc` 13 of 13: each start with its cause, repeated starts counted, 1500 events written
round the two pages with the newest 998 whole, and the core reset 10 times in the middle of writing, some 3300 events
in, with no false entry after it. The log and the Bluetooth bond stayed when the program with Bluetooth took the place
of the one without. During a Bluetooth connection `ble.tc` (28 of 28) wrote 26 000 events while 50 lines of 48 bytes
went over the air and back whole, no slower than without (median 60 ms, slowest 91 ms). In RAM (`CRAFT_LOG=ram`),
with and without Bluetooth: kept over `++rst`, the watchdog, a fault and the core's reset. `endurance.tc` with Bluetooth and
the log in flash 112 of 112, an hour with no restart of its own among them. Unplugged and plugged in again: the log in flash
whole, the bond kept, the start in the log as `asked for` (the ST-LINK's reset, as above).

Not tested: a power cut while the log is written, power on without the board's ST-LINK, edges, the timer, PWM, SPI, a second UART, running from RAM, the console's probe and its **Install on a Nucleo**.
