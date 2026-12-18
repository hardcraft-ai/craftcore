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

A device of your own: copy `examples/hello-esp32` and point its CMakeLists.txt at craftcore; what may be set is at the
top of [craftcore.cmake](craftcore.cmake).

## Updates

ESP-IDF's two places for the program and its bootloader do the work behind the same `++fw` as on a Pico. A new program
runs on trial until `++fw confirm`; a restart before that, or five minutes, brings the previous one back.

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
