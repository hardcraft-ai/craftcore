# craft

A Hardcraft device in a few lines of Rust: the program says what the device answers and what it does meanwhile, and this
crate has the rest (craftcore's line protocol on the board's USB port, firmware update, the watchdog, and the LED, button,
temperature and pins by the same names on every board). It is what the browser IDE's Rust projects are written against;
[examples/hello.rs](examples/hello.rs) is the one they start from.

Boards, as features:

| Board | Feature | Its lines go over | A new program goes in |
| --- | --- | --- | --- |
| Raspberry Pi Pico, Pico W, Pimoroni Tiny 2040 | `pico`, `pico_w`, `tiny2040` | USB | BOOTSEL, `++fw` |
| Raspberry Pi Pico 2, Pico 2 W | `pico2`, `pico2_w` | USB | BOOTSEL, `++fw` |
| Seeed XIAO nRF52840 | `xiao_nrf52840` | USB | its bootloader (serial DFU, or its drive) |
| nRF52 DK | `nrf52dk` | the debugger's serial port | the debug port |
| any board with an STM32F042, F072 or L432 on USB | `stm32f042`, `stm32f072`, `stm32l432` | USB | DFU (`++dfu`) |
| NUCLEO-G071RB, NUCLEO-H563ZI, NUCLEO-WBA55CG | `nucleo_g071rb`, `nucleo_h563zi`, `nucleo_wba55cg` | the ST-LINK's serial port | the debug port |
| NUCLEO-H563ZI with its Ethernet | `nucleo_h563zi_net` | the ST-LINK's serial port, the network | the debug port |
| NUCLEO-WL33CC1 | `nucleo_wl33cc1` | the ST-LINK's serial port | the debug port |
| Silicon Labs xG22 Explorer Kit, xG24 Pro Kit, SixG301 Explorer Kit | `efr32mg22`, `efr32mg24`, `simg301` | the J-Link's serial port | the debug port |
| TI CC2652R LaunchPad | `cc2652` | the XDS110's serial port | the debug port |
| ADI MAX32657EVKIT | `max32657` | the J-Link's serial port | the debug port |
| Microchip SAM E51 and PIC32CM MC00 Curiosity Nano | `same51_cnano`, `pic32cm_cnano` | the debugger's serial port | the debug port |
| Adafruit ESP32-S3 Feather, Seeed XIAO ESP32-C3 and C6 | `feather_esp32s3`, `xiao_esp32c3`, `xiao_esp32c6` | the chip's own USB serial port | the ROM's loader, `++fw` |
| Cytron Maker ESP32 | `maker_esp32` | UART0, on its USB bridge | the ROM's loader, `++fw` |

The boards from the NUCLEO-WL33CC1 to Microchip's have chips that no Embassy library knows: `craft` drives them by their registers itself
(src/bare.rs), and a program reaches the rest of the chip with `craft::reg`. There is no radio on any of them, and no thermometer on
the MAX32657 and the Microchip boards (`temperature()` is 0).

A Pico W's and a Pico 2 W's LED is on the radio chip, whose firmware (Infineon's, 230 kB) the build fetches and the program carries.

```sh
cargo build --release --example hello --features pico
cargo build --release --example hello --features pico2 --target thumbv8m.main-none-eabihf
```

The ESP boards are on [esp-hal](https://github.com/esp-rs/esp-hal), behind ESP-IDF's bootloader and with the partitions of
[fw-esp32](../../fw-esp32): `++fw` puts a program in C in the place of one in Rust, and the other way round, and one that is not
confirmed goes back. They are built with Espressif's Rust, by [tools/webrustc/bundle.py](../../tools/webrustc/bundle.py), which has the linker's
options. An ESP32 has no thermometer. Their Wi-Fi is [esp-radio](https://crates.io/crates/esp-radio), whose threads and memory (88 kB of RAM) are
there only once the board has a network to join or Bluetooth is on.

## On the network

On a Pico W, a Pico 2 W or an ESP board, `++wifi NAME PASSWORD` over USB puts the board on a network; it is kept, sealed
with a key made from the board's id, and joined again after a restart. The board then answers at http://NAME.local/ (the
board tells the address and the name on the console once it has them, and `++wifi` says them again) with the console
page, takes the same lines on TCP port 5025, and answers `++id` on UDP port 5025. From the network neither the network's
settings nor the firmware can be changed. A NUCLEO-H563ZI built as `nucleo_h563zi_net` does the same by its Ethernet
cable, with an address by DHCP; `++net` says its address and the speed, or that there is no cable.

On an ESP board and a Pico 2 W `++ble on` puts the same lines on Bluetooth LE, by the service that the C craftcore has, for the console and
for a phone; it is off until then, and kept as it is set. `++ble` says how it is. A computer connects without pairing; what only
USB may do (settings, `++fw`) is refused until the link is paired, which the board then asks for. The two share one radio: with
Bluetooth on, a page takes 0.6 to 1 s instead of 0.2 s, and `++ble off` gives the radio and the memory back.

A program has the same network: `net()` gives the stack for its own sockets (four at a time) and name lookups, `ip()` the
address; both are `None` while the board is not on a network. [examples/get.rs](examples/get.rs) is a client.

About 70 kB of a Pico W's 508 kB is left for the program itself, 350 kB of a Pico 2 W's 1020 kB. A Pico W has no room for
Bluetooth beside its Wi-Fi: there it is in C only.

## How it runs

The program lives behind the update bootloader ([boot-rp2040](../boot-rp2040), built with its feature `rescue`), whose
count of restarts it clears once it has run for ten seconds: a program that cannot get that far leaves the board in
BOOTSEL after its third start.

There are no Embassy tasks here, because `#[task]` is a procedural macro and the browser's compiler has none: a program's
futures run side by side with `join`.

Tried on a Tiny 2040 (USB port, commands, LED), a Pico W (those, and Wi-Fi) and an emulated RP2040. The Pico 2's program was
started on an emulated RP2350 from its own boot ROM (USB port, commands, LED, button); neither RP2350 board nor a plain Pico
has been tried as such yet, and the Pico 2 W's radio not at all. Of the others the NUCLEO-G071RB's, the NUCLEO-WBA55CG's and
the nRF52 DK's programs ran on emulated chips (UART, commands, pins). Those of the boards without an Embassy library ran on an
emulated core with stand-ins for the chip's registers, side by side with craftcore's C program for the same board: both wrote
the same to the registers, and answered the same. The NUCLEO-H563ZI's
Ethernet ran on an emulated network (DHCP, UDP, TCP, the page, mDNS, 10 and 100 Mbit/s, no cable). The rest are built only. The ESP
boards' programs ran on Espressif's QEMU, behind ESP-IDF's bootloader and with their lines over UART0: the commands, and on all but the
C6 (whose emulated flash reads back wrong) an update, its confirmation and its going back. None of them has been on a real board yet, and their Wi-Fi has
not joined a network: the emulator has no radio. There it was seen that the network is kept over a restart, and that a radio which stops
the program at its start leaves the board answering after the next one (`++wifi` says so).
