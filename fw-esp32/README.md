# craftcore on an ESP32-S3, ESP32, ESP32-C3 or ESP32-C6

On Espressif's [ESP-IDF](https://github.com/espressif/esp-idf) v5.5, as one of its components. Tried on Adafruit's
ESP32-S3 Feather (8 MB flash, no PSRAM); the ESP32 on Cytron's Maker ESP32 (8 MB flash). The ESP32-C3 and ESP32-C6
(RISC-V; Seeed's XIAO boards, `xiao_esp32c3` and `xiao_esp32c6`, or `esp32c3` and `esp32c6` for others) build, with
their own USB serial port for the line protocol and one UART for programs; not yet tried on a board, and the console
does not install them yet (its Code page writes them over `++fw` once they run craftcore).

| | ESP32-S3 | ESP32 |
| --- | --- | --- |
| line protocol | the chip's own USB serial port | UART0 at 115200 baud, behind the board's USB chip |
| `++fw` | yes | yes |
| pins and parts ([hal.h](../common/hal.h)) | yes | yes |
| Bluetooth LE, `++wifi` with the TCP socket | yes | yes |
| why it started (`++last`), the log of events (`++log`) | yes | yes |
| the console from the board itself, `NAME.local` | not yet | not yet |
| loadable modules | not yet | not yet |

## Building

```sh
. /path/to/esp-idf/export.sh
cmake -S examples/hello-esp32 -B build -G Ninja -DCRAFT_BOARD=feather_esp32s3      # or maker_esp32, xiao_esp32c3, xiao_esp32c6, esp32s3, esp32, esp32c3, esp32c6
ninja -C build
```

- `hello-full.bin` is the first installation, at address 0 (an ESP32: 0x1000):
  `python -m esptool -p PORT write_flash 0 build/hello-full.bin`. An ESP32-S3 goes into its ROM's download mode by
  itself; a board whose program does not let it wants BOOT held while RESET is pressed. The [console](../console) writes the same file
  from the browser, nothing installed: **Install a file**, or **Install on an ESP32** for hello.
- `hello.fw` is the program alone, for updates: `python3 fw-pico/tools/update.py PORT build/hello.fw`, or **Update** in
  the console.

A device of your own: copy `examples/hello-esp32`, point its CMakeLists.txt at craftcore and `main/CMakeLists.txt` at
your program; what may be set is at the
top of [craftcore.cmake](craftcore.cmake).

## Updates

ESP-IDF's two places for the program and its bootloader do the work behind the same `++fw` as on a Pico. A new program
runs on trial until `++fw confirm`; a restart before that, or five minutes, brings the previous one back.

`update.py PORT NEW.fw --from OLD.fw` sends only what differs from the program that runs, and the console does so by itself
for a program it has written before. hello with a small change for the Maker ESP32 is 11 kB instead of 925 kB, which at
115200 baud is what takes the time.

On the Maker ESP32 that change took 13 s instead of 137 s over USB, from `update.py` and from the console's own sender, and
32 s over Bluetooth LE, where the whole image would take some 12 minutes (reckoned from its first 15 s). What is left is
mostly the flash being erased and written. Also tried there: a board from before differences gets the whole image, an unconfirmed
program gives way to the previous one, three damaged differences were refused, and after a reset in the middle of one the
program that ran runs on.

## Why it started

`++last` tells what started the chip: `++rst` or an update, the watchdog (five seconds without `craft_poll()`), a fault with
the address of the instruction (`xtensa-esp32-elf-addr2line -pfe hello.elf ADDRESS`, `riscv32-esp-elf-` on a C3 or C6), a program that
gave up (`abort`, a failed `ESP_ERROR_CHECK`), a supply that dipped. Power on and the reset button are one cause on these chips; a
reset the computer makes through an ESP32-S3's own USB port is another.
`++hang` stops the program on purpose and `++hang fault` in a fault, to see it work. On an ESP32 ESP-IDF writes its own
account of a fault to the serial port too.

## The log of events

`++log` lists what happened to the device, the newest 20 entries; `++log 40` everything from entry 40 on, `++log clear`
empties it (over USB or Bluetooth only):

```
log: in flash, next 1725, 3 lines
1721  up 0 s  start: a fault at 0x400d8da6, lr 0x400d99de
1723  up 0 s  the same start 1 more time
1724  up 0 s  start: the watchdog
```

Every start is an entry with its cause, a new version of the program is one, and a device adds its own with
`craft_log()` ([common/log.h](../common/log.h)), from the main task: events and up to two numbers, never what a user typed.
A start like the one before it is only counted. "Another cause" has ESP-IDF's number for it (`esp_reset_reason_t`: 4 a
program that gave up, 8 deep sleep, 9 the supply).

Where the log is (`-DCRAFT_LOG=`):

| | Keeps over | Costs |
| --- | --- | --- |
| `flash` | restarts, power cuts, a new program | the last 8 kB of the partition for data (`craft` in [partitions.csv](partitions.csv), 510 entries), 3 kB of program |
| `ram` | restarts, not a power cut nor the reset button: the newest 8 entries | 136 bytes of RTC memory |
| `off` | | |

A program that keeps data of its own in the `craft` partition leaves its last 8 kB alone.

## Radio

Bluetooth LE carries the same service as on a Pico W, so the console's **Bluetooth** button finds the board; commands
want a paired, encrypted link, and the bond is kept. `++wifi NAME PASSWORD` over USB or Bluetooth joins a network: the
line protocol answers on TCP port 5025, and a UDP `++id` to the same port, also broadcast, is answered with the name. Over
TCP nothing of the board itself can be changed. The name and password are stored encrypted with a key made from the
chip's address, which keeps them from a casual look at the flash and no more.

A build folder made before a change of [sdkconfig.defaults](sdkconfig.defaults) keeps its old settings: delete it.

## Pins

`GPIO5`, or `IO5`. Not given out: the LED, USB (GPIO19 and 20) and the flash (GPIO26 to 32) of an ESP32-S3; UART0
(GPIO1 and 3) and the flash (GPIO6 to 11) of an ESP32, whose GPIO34 to 39 are inputs without pulls. The rest is in
[NOTES.md](NOTES.md).

## Tests

[examples/hello-esp32/tests](../examples/hello-esp32/tests) has the TestCraft suites for hello on a board behind a USB
serial chip, or an ESP32-S3 on USB itself: `health.tc`, `provision.tc`, `log.tc` and `endurance.tc`; see [testing](../testing/README.md).
`tools/reset.sh` resets the chip for them through the port's control lines, `tools/flash.sh` updates the program.

On the Maker ESP32 (hello 0.1.1): `health.tc` 7 of 7, the reset pin among them. `log.tc` 13 of 13: each start with its cause,
repeated starts counted, 1200 events round the two sectors, and the reset pulled 10 times in the middle of writing, some
350 events in, with no false entry after it. A fault's address was the line that made it. The log in RTC memory was there after a restart, a
fault and the watchdog. `provision.tc` 4 of 4 (0.9 MB in 131 s at 115200 baud). `endurance.tc` 112 of 112: 100 restarts, 5 faults, 10
hangs, 5000 lines back whole and an hour of commands, 349 rounds, with no restart of its own.

On the ESP32-S3 Feather (hello 0.1.1), on its own USB port: `provision.tc` 4 of 4 (0.9 MB in 18 s), `health.tc` 7 of 7, `log.tc`
13 of 13, the same resets among them, `endurance.tc` 112 of 112 (the slowest line 2.2 ms, the hour 349 rounds, no restart of
its own). The program built by the console's compiler instead: a fault, the watchdog and the log
the same.

Power cut: on both boards the USB cable was pulled out and put back. The entries from before it were unchanged, and one new
entry followed, `start: power on`.

Not tested: a power cut in the middle of a write, and `++last` and the log on an ESP32-C3 and C6 (built only).
