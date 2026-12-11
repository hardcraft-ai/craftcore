# console

A serial console in the browser for Hardcraft devices, and for any other serial device: one HTML file, no
dependencies, nothing to install. Served from main at **https://hardcraft-ai.github.io/craftcore/**.

- **USB** through Web Serial: a Pico's own USB port, or a USB serial adapter on a board's UART (speed from the list).
- **Bluetooth LE** through Web Bluetooth: a Pico W or Pico 2 W running craftcore (its line service).
- A device that answers `++id` is a Hardcraft device: the console names it and makes a button for each of its
  commands from `++help`. Anything else gets a plain line terminal.
- **Firmware:** a Pico restarts into its drive (BOOTSEL) from a button, by `++bootsel` or by the Pico SDK's 1200 baud
  signal; a Hardcraft device on an RP2040 takes a `.fw` file over USB through its update bootloader (the steps of
  `fw-pico/tools/update.py`).
- **Install** writes a `.uf2` onto a Pico in BOOTSEL through its boot ROM's own USB interface (PICOBOOT, over
  WebUSB): erased, written and read back sector by sector, then the Pico restarts. Nothing to drag. Windows needs a
  driver for that interface on an RP2040; there the drive is the way.
- **Over Wi-Fi:** a Pico W or Pico 2 W on the network serves this same page itself at `http://NAME.local/`
  (gzipped into its firmware, about 11 kB) and a WebSocket at `/ws`, one more link of the line protocol. As on the
  TCP socket, nothing that changes the device (Wi-Fi settings, firmware, BOOTSEL) is taken over it. When the console
  meets a device over USB or Bluetooth it asks `++wifi` and keeps the device's name and address in the browser:
  "Your devices on Wi-Fi" links to each. No fixed address is needed, nor anything in the cloud.
- The first steps with a new Pico, and the [hello](../examples/hello) firmware for each board, are on the page.

Chrome and Edge on a computer have both interfaces; Chrome on Android has Web Bluetooth. Firefox and Safari have
neither. The page needs https or localhost: `python3 -m http.server` in this folder serves it for a try.
