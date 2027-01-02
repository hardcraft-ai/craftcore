# console

A serial console in the browser for Hardcraft devices, and for any other serial device: one HTML file, the
compiler's worker and the chat's module, nothing to install. Served from main at **https://hardcraft-ai.github.io/craftcore/**.

- **USB** through Web Serial: a Pico's own USB port, or a USB serial adapter on a board's UART (speed from the list).
- **Bluetooth LE** through Web Bluetooth: a Pico W, Pico 2 W or nRF52840 board running craftcore (its line service). The
  Rust hello connects without pairing and asks to pair only when a command needs an encrypted link (`++wifi` with a
  password): accept the computer's dialog and send the command again.
- A device that answers `++id` is a Hardcraft device: the console names it and makes a button for each of its
  commands from `++help`. Anything else gets a plain line terminal.
- **Firmware:** a Pico restarts into its drive (BOOTSEL) from a button, by `++bootsel` or by the Pico SDK's 1200 baud
  signal; a Hardcraft device with an update bootloader takes a `.fw` file (the steps of `fw-pico/tools/update.py`):
  one on an RP2040 or RP2350 over its own USB, and a board behind a serial adapter over that, as the Rust hello on a
  LoRa-E5 mini is. The page waits through the silence while the bootloader exchanges the programs, and after a
  restart it opens the same device again, not another one it has leave to open. Tested with a LoRa-E5 mini behind
  its adapter (78 kB: sent in 14.3 s, running and confirmed 24.6 s from the start) and a Pico on its own USB (sent
  in 1.3 s, confirmed after 5.0 s), the page having leave to open both.
  The page keeps the last dozen programs it has sent, in the browser's own storage. When the device runs one of them and its
  craftcore can take it, only the difference goes (`delta.js`); otherwise, or after an update that failed, the whole image.
- **Install** writes a `.uf2` onto a Pico in BOOTSEL through its boot ROM's own USB interface (PICOBOOT, over
  WebUSB): erased, written and read back sector by sector, then the Pico restarts. Nothing to drag. Windows needs a
  driver for that interface on an RP2040; there the drive is the way.
- **DFU:** an STM32 in its boot ROM's DFU mode (USB 0483:df11, *STM32 BOOTLOADER*) takes a `.bin` (at the start of
  flash), `.hex` or `.dfu` file with the same button, over WebUSB with ST's DFU extensions ([dfu.js](dfu.js)). The
  flash's pages come from the ROM's memory map; a page is erased and written only when it differs, the rest of a page
  the file ends in is kept, every page written is read back, and then the board starts the program. Windows needs
  the WinUSB driver for the DFU interface.
- **ESP32, ESP32-S3, C3 and C6:** hello, or a whole `.bin` with **Install a file**, through the loader in the chip's ROM over Web
  Serial ([esp.js](esp.js)). The page restarts the board into the loader itself. Only pieces that differ are written,
  each is checked by its MD5, and the stored settings are left as they are. The IDE's **Code** builds for these chips
  with the ESP build of the compiler, and writes the program over `++fw` when the board runs craftcore (the ROM's loader
  otherwise).
- **Microchip Curiosity Nano:** **Install on a Curiosity Nano** writes hello through the board's own debugger and opens its
  serial port; nothing else is in the browser's lists.
- **ST Nucleo:** **Install on a Nucleo** does the same on a NUCLEO-H563ZI, NUCLEO-G071RB, NUCLEO-WBA55CG or NUCLEO-WL33CC1, through its own ST-LINK.
- **Debug probe:** any board, with or without a bootloader, through an SWD probe on its debug pins: a SEGGER J-Link
  ([jlink.js](jlink.js)) or a CMSIS-DAP v2 probe ([cmsisdap.js](cmsisdap.js); a Pico with
  [probe-pico](../examples/probe-pico) is one), or the CMSIS-DAP v1 probe of Microchip's Curiosity Nano boards, over
  WebHID (**A Curiosity Nano…** in the list), or the STLINK-V3 or ST-LINK/V2-1 of ST's Nucleo and Discovery boards
  ([stlink.js](stlink.js)). [swd.js](swd.js) is the debug port and the core on top of any of them: the
  chip's identity, halt, run, reset, registers and memory. [flash.js](flash.js) writes the flash from the chip's own
  flash controller registers, page by page, skipping pages that already hold the program, and reads every page back.
  Flash writing: nRF52, nRF5340 (its application core), STM32F0 and F1, EFR32 Series 2, SiXG301 (Series 3: its Secure Engine writes the flash, a
  whole code region at a time), CC13x2 and CC26x2 (these over JTAG, through TI's ICEPick,
  [icepick.js](icepick.js); their flash is written by functions in the chip's ROM), MAX32657, SAM D5x and E5x, PIC32CM MC, STM32H562, H563 and H573, STM32G03x to G08x, STM32L41x to L46x, STM32WBA52 to WBA55, STM32WL30 to WL33. Tested with the XDS110 of a CC2652R
  LaunchPad (352 kB read in 6 s, 16 kB written in 1.2 s). Tested with a J-Link OB on a SiMG301 (12 kB written in 0.8 s) an EFR32MG24 (24 kB written in 1.1 s) and an EFR32MG22 (512 kB) and a J-Link
  on an STM32F103 (32 kB written in 2.8 s, unchanged pages in 0.2 s), and with probe-pico on a Pico 2 W on the same
  STM32F103 (32 kB read in 0.2 s, written in 2.9 s). On a
  MAX32657EVKIT through its J-Link: 8 kB written in 0.5 s, 200 kB in 12 s. On a SAM E51 Curiosity Nano through its nEDBG: 12 kB written in 2.7 s, 200 kB in 42 s; on a
  PIC32CM MC00 one 19 kB in 8 s. On a NUCLEO-H563ZI through its ST-LINK: 11 kB written in 0.2 s, 2 MB in 9 s; on a
  NUCLEO-G071RB 10 kB in 0.5 s. On an STM32L432 through a J-Link: 34 kB. Tried on an nRF52 DK (17 kB) and an nRF5340 DK (20 kB) through their J-Links. Not yet tested on a target: the STM32F0, STM32WBA and STM32WL3 flash drivers,
  and the RP2040 (multi-drop SWD, no flash writing).
- **Build and Run** (the [IDE](ide)): a project's one program is built for each of its boards, up to four at once, and
  **Run** puts it on those that are plugged in, one after another. An error is told once, with the boards that meet it, and
  the programs can be taken as one .zip. Each board has a tab with its own serial lines under the editor; the ports of all
  of them stay open, so every tab goes on while another is looked at. The + after the tabs puts the project on one more board, the − on a tab takes that board off.
- **Rust, step by step** (the [IDE](ide)): eight small lessons ([lessons.js](ide/lessons.js), the last one for a board with
  Wi-Fi), each a program with one thing to change. After Run the page asks the board itself whether it is right. Each
  lesson is kept as it was left. `tests/rust.mjs` builds every start and every answer for every board.
- **Run in RAM** (the [IDE](ide)): on a board with a debug probe the browser's compiler can link the program to run from
  the RAM, and the probe loads and starts it (`t.runFromRam()` in swd.js). The flash is not touched, which is quicker
  and wears nothing: 8.5 kB on a SiMG301 runs in 0.3 s (0.9 s through the flash), 13 kB on a CC2652R in 0.4 s. Three
  quarters of the RAM take the program, the rest its data and stack. A restart goes back to the program in the flash,
  which must hold one; on a CC2652R `++rst` starts the RAM's program again while the debugger's JTAG is on, and the
  page's Reset goes back. For EFR32, SiXG301, CC26x2, MAX32657, SAM E51, PIC32CM MC, STM32H563, STM32G071, STM32L432, STM32WBA55, STM32WL33 and the nRF52 DK
  (tried on the SiMG301, the CC2652R, the MAX32657, the SAM E51, the PIC32CM MC, the STM32H563, the STM32G071 and the STM32L432); not for an STM32F0, whose interrupt table cannot
  be moved the same way, nor a Pico yet.
- **i.MX boards:** a page of their own, [imx/](imx/index.html), brings up an i.MX 6 or i.MX 7 Linux board: U-Boot goes into its
  memory through the chip's boot ROM over WebHID ([sdp.js](sdp.js)), and then its storage is written and its system
  started through U-Boot's fastboot over WebUSB ([fastboot.js](fastboot.js)). It takes U-Boot's own `u-boot.imx`, or a
  board's package ([tools/imx](../tools/imx), [imx.js](imx.js)). Tested on an i.MX 7Dual board: U-Boot in memory in
  0.8 s, an image of 946 MB written in 59 s, read back and compared. The i.MX 6 chips speak the same protocol and are not yet tested.
- **Over Wi-Fi:** a Pico W or Pico 2 W on the network serves this same page itself at `http://NAME.local/`
  (gzipped into its firmware, about 11 kB) and a WebSocket at `/ws`, one more link of the line protocol. As on the
  TCP socket, nothing that changes the device (Wi-Fi settings, firmware, BOOTSEL) is taken over it. When the console
  meets a device over USB or Bluetooth it asks `++wifi` and keeps the device's name and address in its list of devices,
  which links to each. No fixed address is needed, nor anything in the cloud.
- **Your devices:** every Hardcraft device the console has met, kept in this browser only: its name, serial number,
  board (linked to its ModuleCraft description where there is one), firmware, how it was reached (USB, Bluetooth,
  Wi-Fi), a name of one's own, what it is used for (free, development, testing, lent out, broken) and a note.
  Opening the page asks every board plugged in that the browser may already reach who it is, and connects to it when
  it is the only one; a board plugged in while nothing is connected is connected to, when the page is in front (else
when it comes to the front: an update run from a terminal keeps the port it restarts). **Add a USB device** is needed
  once per board. Only boards that are surely Hardcraft devices are asked without a click: a Pico running hello
  (2e8a:000a) and kinds of board that have answered before; never a debug probe's serial port (a Pico debug probe, a
  J-Link), which leads to whatever is wired to it, nor Raspberry Pi's other devices. **Connect** on a device takes USB when it is plugged in, else Bluetooth, else its page on
  Wi-Fi. A Pico in BOOTSEL that the browser may reach (WebUSB, allowed once through **Install**) gets a card of its
  own with hello for each kind of board in one click; the boot ROM's USB serial number is not the device's own, so a
  device sent into BOOTSEL from the console is remembered by it and named there, its own kind of board first. The
  list can be saved to a file and loaded on another computer. A shared, lasting list of devices belongs
  to the IDE, not here.
- **Code:** an editor with hello's `main.c`. **Build** compiles it in the browser with clang and links it with lld
  (one WebAssembly program, [webcc.js](webcc.js) running it in a worker on files in memory) against the rest of the
  firmware, built beforehand: the Pico SDK, craftcore and the C library, a bundle per board. Nothing goes to a server;
  a change builds in a fraction of a second. **Build and install** then puts it on the Pico on USB: into BOOTSEL,
  only the flash sectors that changed are written (the user's object is linked last, so that a change moves little),
  and the console connects again. Errors come from clang, with its line and column. The compiler (about 20 MB) and
  the bundle (2 to 4 MB) are loaded once. How both are made: [tools/webcc](../tools/webcc). Pico, Pico W, Pico 2,
  Pico 2 W and Tiny 2040; the downloadable `.uf2` of an RP2350 carries the block its erratum E10 asks for. STM32F042 and STM32F072
  boards too, with [hello-stm32](../examples/hello-stm32): *Build and install* sends `++dfu` and writes the program
  through the chip's DFU bootloader (the first time, start the board in DFU with BOOT0); an STM32L432 with USB the same
  way, with [hello-stm32l4](../examples/hello-stm32l4). And the Seeed XIAO nRF52840, with
  [hello-nrf52](../examples/hello-nrf52): a 1200 baud touch takes it into its Adafruit bootloader, and
  [nrfdfu.js](nrfdfu.js) sends the program over the bootloader's serial port.
- **AI:** a chat with Claude beside the editor ([chat.js](chat.js)) that does what the user would: reads and edits
  `main.c`, builds it, installs it on the Pico, sends lines to the device and reads what it answers, and reads the
  headers of the bundle (craftcore, the Pico SDK) rather than guessing an API. It runs on the visitor's own Anthropic
  API key, kept in the browser and sent only to api.anthropic.com, straight from the page: no server of ours, and
  the cost is on the visitor's account. The Anthropic SDK is made into one module for the browser by
  [tools/chat/build.sh](../tools/chat/build.sh) when the page is published; `chat.js` works on any page that gives
  it a system prompt and its own tools.
- The first steps with a new Pico, and the [hello](../examples/hello) firmware for each board, are on the page.

Chrome and Edge on a computer have both interfaces; Chrome on Android has Web Bluetooth. Firefox and Safari have
neither. The page needs https or localhost: `python3 -m http.server` in this folder serves it for a try.
