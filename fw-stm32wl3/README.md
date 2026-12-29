# fw-stm32wl3

craftcore for ST's STM32WL33, as on the NUCLEO-WL33CC1: a Cortex-M0+ at 64 MHz with 256 kB of flash, 32 kB of RAM
and a sub-GHz radio.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on USART1 (115200 baud, 8N1). On the board that is the serial port of its own debugger, the
  ST-LINK/V3 (its first port). Received bytes go into a ring from the UART's interrupt.
- The name and serial number (`++id`) from the chip's own 64-bit number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in some four seconds.
  `++last` says what started the chip (the watchdog, a lockup, a software reset, power on, the reset pin); `++hang`
  stops the program on purpose, for a test of the watchdog (over the serial port only). After a fault `++last` gives
  the address of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line);
  `++hang fault` faults on purpose.
- A log of events that outlives restarts, power cuts and a new program: `++log` ([below](#the-log-of-events)).
- The pins, edges, a timer, SPI, UART, PWM and the ADC of [common/hal.h](../common/hal.h).
- The sub-GHz radio with `++radio`: 2-GFSK packets of up to 255 bytes in the radio's basic format (preamble, the sync
  word 0x88888888, a length byte, whitening, a 16-bit CRC), sent with `++radio send HEX` and received with
  `++radio listen` (each packet comes out as a line `rx -71dBm len 4 01020304`), the signal level with `++radio rssi`.
  The frequency (826 to 958, 413 to 479 and 276 to 318 MHz), data rate, deviation, channel filter and power (-20 to
  16 dBm on the board's high-power output) are set with `freq`, `rate`, `dev`, `bw` and `power`; it starts at
  868.3 MHz, 38400 bps, 20 kHz deviation, a 100 kHz filter and 10 dBm. Mind the duty cycle of the band you send in.
- The ADC in millivolts from 0 to 3.6 V on PB0 to PB3 and PB5 (PA2, PA3 and PB4 are the debug port and the LED on the board), with ST's gain and
  offset for each chip and 16 samples averaged; `wl3_adc()` and `wl3_temperature()` in
  [src/stm32wl3.h](src/stm32wl3.h) read VBAT and the chip's temperature.
- No update bootloader: a program goes in through the debug port, at the start of the flash (0x10040000), with
  [tools/flash.sh](tools/flash.sh).

The core and its parts run at 64 MHz from the chip's own oscillator; the 48 MHz crystal is started, and the
oscillator locked to it, at the first `++radio`.

## The log of events

`++log` lists what happened to the device, the newest 20 entries: each start with its cause, a new version of the
program, and the device's own events (`craft_log()` in [common/log.h](../common/log.h)). `++log 40` gives everything from entry 40 on,
`++log clear` empties it (over a trusted link only). How it works and what a listing looks like:
[fw-stm32g0](../fw-stm32g0/README.md#the-log-of-events). Where it is (`CRAFT_LOG`):

| | Keeps over | Costs |
| --- | --- | --- |
| `flash` | restarts, power cuts, a new program | the last 4 kB of flash (two pages, 254 entries), 3.3 kB of program |
| `ram` | restarts, not power cuts | the newest 8 entries in 172 bytes of RAM, 2.2 kB of program |
| `off` | | nothing: `++log` says there is none |

While an entry is written, or a page erased once in 127 entries, the program waits in RAM with its interrupts off: bytes that
come to a UART meanwhile can be lost.

## Building

```sh
cmake -S examples/hello-stm32wl3 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32wl3/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_wl33cc1` | its name in `++fw`; another name is a board of your own: say the rest |
| `CRAFT_CHIP` | `stm32wl33cc` | the only one so far |
| `CRAFT_LED` | `PB4-` | the LED's pin, `-` for one that lights low, empty for none |
| `CRAFT_BUTTON` | `PA0-` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_LOG` | `flash` | where the log of events is: `flash`, `ram` or `off` |
| `CRAFT_UART` | `PA1,PA15` | TX and RX pins of USART1 |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by
[fw-stm32h5/tools/pins.py](../fw-stm32h5/tools/pins.py).

## Installing

```sh
sh fw-stm32wl3/tools/flash.sh build/hello.bin [ST-LINK serial number]
```

OpenOCD 0.12 or later (`OPENOCD` names another than the one on the path) has no flash driver for the chip: the
script writes it through the flash's command registers ([tools/flash.tcl](tools/flash.tcl)), reads it back
against the file and starts the program. It says `wl3: verified` and ends with 0 only when the flash holds the
file.

## Tests

[examples/hello-stm32wl3/tests](../examples/hello-stm32wl3/tests) has the TestCraft suites for hello on the
board: `health.tc` (commit), `provision.tc` (a board put into use: the released hello.bin written and read
back, then everything tried once) and `endurance.tc` (nightly). The board is named by its ST-LINK's serial number, and
may be plugged into another computer of the bench (`host`); see [testing](../testing/README.md).

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM at 0x20000100, to try a change without writing the
flash ([common/ramrun.cmake](../common/ramrun.cmake)).

## Tested

On a NUCLEO-WL33CC1 through its own ST-LINK/V3 and OpenOCD: hello run from RAM and written to flash (9 to 17 kB in a
few seconds through the flash's command registers), starting from the flash after a reset. hello's commands over the
serial port; inputs with pull-ups and pull-downs on both ports, the board's three buttons, edges on both ports, the
timer at 1 and 10 kHz, PWM from 50 Hz to 100 kHz on TIM2 (one frequency for all its pins), 0 and 100 percent, SPI1
and SPI3 from 1 to 32 MHz, an I2C scan, the watchdog restarting a core left in a loop and one stopped by a fault, and
the reason for the last reset. The ADC on all eight of its pins held up and down by the PWR block's pulls (3303 to
3311 mV up, 0 mV down on the free pins), VBAT (3308 mV) and the chip's temperature (16.7 C in a cool room). The
radio sending 32-byte packets at 0 dBm on 868.3 MHz, seen on a HackRF sweep at 868.28 MHz some 40 dB over the
noise; every packet ended with TX done, on 868.3, 433.92 and 300 MHz. Listening, the radio stays in its receive
state with carrier sense and the preamble detector running, and reads the noise at -103 to -107 dBm.

With the suites (0.1.1, through an ST-LINK on another computer, reached with ssh): `health.tc` 7 of 7; `provision.tc` 5 of 5 (written and
verified in 8.6 s, answering 0.9 s after); of
`endurance.tc`, 100 restarts each answering again with `++up` at 102 to 119 ms, the radio started after 20
restarts hearing -102 to -108 dBm each time, and 5000 lines of 48 bytes back whole (median 14 ms, slowest 115 ms
through ssh), and an hour of `++id` and `++up` every ten seconds: 349 rounds, every one answered, no restart of
its own.

With `++last` and `++hang`, the suites again: `health.tc` 9 of 9, `++last` after `++rst` a software reset; of
`endurance.tc`, a hung program started again by the watchdog 5 times out of 5, 3.77 to 3.78 s after `++hang`, `++last`
saying so, and the radio starting after it. The rest of `endurance.tc` passed as before: 100 restarts, the radio after
20 of them, 5000 lines whole (slowest 169 ms) and an hour with every answer and no restart of its own. The reset pin,
pulled low by the ST-LINK: the chip starts again and `++last` says it was the pin. Its USB pulled out and put back:
power on. A fault on purpose, 5 times: each time `++last` gave the address of the faulting instruction, and after the
next hang no fault.

The log of events (0.1.2): `log.tc` 13 of 13: each start with its cause, repeated starts counted, events written round
the two pages with the newest 228 whole, and the reset pin pulled 10 times in the middle of writing, some 1400 events
in, with no false entry after it. The log stayed while another build was written over the program and back. In RAM
(`CRAFT_LOG=ram`): kept over `++rst`, the watchdog, a fault, the core's reset and the reset pin. `endurance.tc` with the
log in flash passed as before, an hour with no restart of its own among it. With the board unplugged and plugged in
again the log in flash was whole, and the new start in it as "power on".

Not tested yet: a power cut in the middle of writing the log, `++last` after a lockup, the LED seen lit, SPI and I2C with a device, the ADC against a meter, a UART other than the
console's, a module, a packet received (that wants a second sender of the same format), the radio's power
against a meter, the low-power modes.
