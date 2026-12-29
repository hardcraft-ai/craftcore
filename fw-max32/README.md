# fw-max32

craftcore for Analog Devices' MAX32657, as on the MAX32657EVKIT.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on the chip's UART (115200 baud, 8N1). On the kit that is the serial port of its own J-Link: the
  console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring from the UART's
  interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's own serial number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts within some five seconds. It counts on
  while a debugger holds the core, so the console's debug page turns it off for that time.
- `++last`: what started the chip (the watchdog, `++rst`, power on, the reset pin); after a fault, the address of the
  instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang` stops the program on purpose,
  `++hang fault` in a fault. How it is told: [NOTES.md](NOTES.md).
- A log of events over its restarts: `++log`, the newest 64 ([common/log.h](../common/log.h)), in RAM, so not over a power cut.
- `max32_flash_read()`, for the flash's error correction (below).
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section, with the
  kit's J-Link, writes the `.bin` at the start of the flash (0x11000000), or the `.hex`; from the command line,
  `sh fw-max32/tools/flash.sh build/hello.bin PROBE`, with the J-Link's serial number.

The core runs at 50 MHz from the chip's own oscillator, so no crystal is needed. The program runs in the secure state,
where the chip starts it, and has the whole chip: flash and RAM go by their secure addresses (0x11000000 and
0x30000000). The Bluetooth radio is not used.

## The flash and its error correction

The flash is written 16 bytes at a time, and keeps error correction bits beside each 16. Two things follow:

- **Each 16 bytes are written once** between erases of their page (8 kB): a second write would not match the
  correction bits of the first. Writing 0xFF counts too.
- **Blank flash does not read as 0xFF throughout.** An erased 16 has correction bits that do not fit, and the chip
  "corrects" one bit: its last byte reads as 0xFD. The chip flags it, and its correction bits, all ones, tell it from
  data that really holds 0xFD.

`max32_flash_read(addr, to, n)` reads with that in mind: blank flash comes out as 0xFF, and it returns how many of the
16-byte units were blank. The console's flash writing leaves what is outside the program blank, so that a program can
write there later.

## Building

```sh
cmake -S examples/hello-max32 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-max32/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `max32657` | the board's name in `++fw` and `++id` |
| `CRAFT_LED` | `P0.13` | the LED's pin, `P0.13-` for one that lights low, empty for none |
| `CRAFT_BUTTON` | `P0.12-` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_UART` | `P0.9,P0.5` | TX and RX pins of the UART |

The defaults are the kit's: the green LED on P0.13, the J-Link's serial port on P0.9 (TX) and P0.5 (RX). Its button SW2
is on P0.12. `-DCRAFT_LOG=OFF` leaves the log out (2 kB of flash, 1 kB of RAM).

The build fetches Arm's CMSIS core headers and Analog Devices' register headers, file by file, each checked against
its SHA-256; see NOTICE.

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM, to try a change without writing the flash: a debug
probe loads it and starts it ([common/ramrun.cmake](../common/ramrun.cmake); the IDE's **Run in RAM** does all of it).

## Tested

On a MAX32657EVKIT, through its own J-Link: the program written to flash (8 kB in 0.5 s) and run from RAM (0.2 s),
`++ver`, `++id`, `++fw`, `++led`, `++pin`, `++flash`, `++watch` and `++rst` over its serial port, the watchdog
restarting a core left in a loop, blank flash told from written, and the same built by the browser's compiler. Not
tested: the chip's low-power modes, its radio, and the non-secure state.

The suites of [examples/hello-max32](../examples/hello-max32/tests): provisioning, health, the log, and endurance (a hundred
restarts, five faults and five hangs brought back by the watchdog, 5000 lines, an hour of questions every ten seconds without
a missing answer or a restart). A cut of the
supply: `++last` says power on, and the log begins again.
