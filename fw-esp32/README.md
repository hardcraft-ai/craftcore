# craftcore on an ESP32-S3 or ESP32

On Espressif's [ESP-IDF](https://github.com/espressif/esp-idf) v5.5, as one of its components. Tried on Adafruit's
ESP32-S3 Feather (8 MB flash, no PSRAM); the plain ESP32 is built, not yet tried.

| | ESP32-S3 | ESP32 |
| --- | --- | --- |
| line protocol | the chip's own USB serial port | UART0 at 115200 baud, behind the board's USB chip |
| `++fw` | yes | yes |
| pins and parts ([hal.h](../common/hal.h)) | yes | yes |
| Wi-Fi, Bluetooth | not yet | not yet |
| loadable modules | not yet | not yet |

## Building

```sh
. /path/to/esp-idf/export.sh
cmake -S examples/hello-esp32 -B build -G Ninja -DCRAFT_BOARD=feather_esp32s3      # or esp32s3, esp32
ninja -C build
```

- `hello-full.bin` is the first installation, at address 0 (an ESP32: 0x1000):
  `python -m esptool -p PORT write_flash 0 build/hello-full.bin`. An ESP32-S3 goes into its ROM's download mode by
  itself; a board whose program does not let it wants BOOT held while RESET is pressed.
- `hello.fw` is the program alone, for updates: `python3 fw-pico/tools/update.py PORT build/hello.fw`, or **Update** in
  the console.

A device of your own: copy `examples/hello-esp32` and point its CMakeLists.txt at craftcore; what may be set is at the
top of [craftcore.cmake](craftcore.cmake).

## Updates

ESP-IDF's two places for the program and its bootloader do the work behind the same `++fw` as on a Pico. A new program
runs on trial until `++fw confirm`; a restart before that, or five minutes, brings the previous one back.

## Pins

`GPIO5`, or `IO5`. Not given out: the LED, USB (GPIO19 and 20) and the flash (GPIO26 to 32) of an ESP32-S3; UART0
(GPIO1 and 3) and the flash (GPIO6 to 11) of an ESP32, whose GPIO34 to 39 are inputs without pulls. The rest is in
[NOTES.md](NOTES.md).
