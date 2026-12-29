# hello on a Raspberry Pi Pico, in Rust

craftcore's hello for a Raspberry Pi Pico (RP2040), on [Embassy](https://embassy.dev). The line protocol is on the
Pico's own USB, as a serial port: no adapter and no probe. Besides what every craftcore device answers:

| | |
|---|---|
| `++blink [ms]` | blink the LED every ms milliseconds; 0 stops. Remembered over a restart and a firmware update |
| `++bootsel` | restart into the Pico's own USB drive (BOOTSEL), to put another program on it |
| any other line | answered with `hello, ` and the line |

This is craftcore's first link in Rust that is not a UART: USB from [embassy-usb](https://crates.io/crates/embassy-usb),
one serial port (CDC ACM). The next version of the program comes over that port (`++fw`), and the setting is kept in
the flash by [craftcore-store](../craftcore-store). The program is 45 kB.

## Build and install

Rust with the target `thumbv6m-none-eabi` (`rustup target add thumbv6m-none-eabi`) and
[picotool](https://github.com/raspberrypi/picotool).

The program lives behind the update bootloader, which goes in first, once per board
([boot-rp2040](../boot-rp2040), where the flash layout is too). Hold the Pico's BOOTSEL button while plugging it
in, then:

```sh
picotool erase -r 0x10008000 0x10010000     # a Pico that had other firmware: empty notes and settings
(cd ../boot-rp2040 && cargo run --release)  # the bootloader; the Pico stays in BOOTSEL
cargo run --release                         # the program, and a restart into it
```

From then on the button is not needed: `++bootsel`, or anything that sets the port's speed to 1200 baud, brings
the drive back.

```
$ screen /dev/ttyACM0
++id
hello-1a2b3c, serial E660123456789ABC, fw-rust-pico 0.2.0
world
hello, world
++fw
fw-rust-pico 0.2.0 (pico_rust), boot 0.1.0, normal, slot B: empty
```

## The next version, over USB

Give the program a new version in Cargo.toml, build it, pack it and send it:

```sh
cargo build --release
(cd ../fwpack && cargo run --release -- \
    ../hello-pico/target/thumbv6m-none-eabi/release/hello-pico pico_rust 0.2.1 ../hello-pico/hello.fw)
python3 ../../fw-pico/tools/update.py /dev/ttyACM0 hello.fw
```

```
adapter: hello-1a2b3c, serial E660123456789ABC, fw-rust-pico 0.2.0
before:  fw-rust-pico 0.2.0 (pico_rust), boot 0.1.0, normal, slot B: empty
sent 44844 bytes in 0.7 s
back after 10.1 s: hello-1a2b3c, serial E660123456789ABC, fw-rust-pico 0.2.1
after:   fw-rust-pico 0.2.1 (pico_rust), boot 0.1.0, trial 299 s left, slot B: empty
ok confirmed | fw-rust-pico 0.2.1 (pico_rust), boot 0.1.0, confirmed, slot B: empty
slots:   A ok 0.2.1, B no manifest
```

Or in a browser: the [console](../../console), **Update from a .fw file…**. Either way the image is checked on the
board before anything is exchanged, the new program runs on trial and is confirmed once it answers with the new
version, and a program that does not come up, or that nobody confirms within five minutes, is exchanged back at the
next restart. The seconds of silence after `++fw install` are the exchange: all 512 kB of both slots, whatever the
program's size, during which the Pico is off USB.

## Things to know

- The serial number is the unique id of the Pico's flash chip, as in the C firmware: the same board has the same
  name and number whichever of the two runs on it. USB gives the same number as the port's serial number.
- The port has the USB ids of the Pico SDK's own serial port (2e8a:000a), so a computer and the console treat it as
  they treat a Pico with the C firmware.
- The update files are not the C firmware's: the target is `pico_rust` and the flash layout another, and each
  refuses the other's file. From one to the other the way is the boot ROM's drive.
- A program put in with picotool brings no manifest: `++fw verify` says `A no manifest`, or `A DAMAGED` when an
  earlier update left one. The next update over `++fw` puts that right.
- The watchdog runs from the start, with four seconds. The main loop comes round twice a second at least.
- A reply the computer does not take within half a second is dropped: a port nobody reads does not stop the device.
- A line is at most 511 bytes; the rest of a longer one is dropped.
- The feature `rescue` (`cargo run --release --features rescue`, in the bootloader too) is for trying a program on
  a Pico nobody is near: a panic, or 15 seconds in which no computer has taken the device into use, goes to the
  boot ROM's drive, and so does the bootloader at the third start in a row that none did, instead of leaving a
  board that needs its button pressed.

## Tested

On a Pico, from a Mac, bootloader and program installed with the commands above. `++id` gave the name and serial
number the C firmware gives on the same board, and the port's USB serial number was the same. Lines whose replies
are 64, 65, 128, 192, 408 and 512 bytes came back whole (a reply that fills its last USB packet needs an empty one
after it); a line of 600 bytes was answered cut at 511. `++blink 3000` still answered 3000 after 12 seconds with
nothing sent, so the watchdog had not restarted it, and after `++rst`: the port was gone 0.3 s after the command
and answering again at 0.6 s. Setting the port to 1200 baud brought the drive up in 1.7 s; `++bootsel` did the
same.

Firmware update: 0.2.1 sent with `update.py` (45 kB in 0.7 s, back after 10 s, on trial, confirmed, slot A checked
against its SHA-256); 0.2.2 from the browser console (Chrome), running and confirmed 11.5 s from the start, the
page having leave to open another serial device too; 0.2.1 again and left unconfirmed: five minutes later the
board had restarted by itself and answered as 0.2.2, "reverted", with both slots whole. `++blink` answered the
same after each of these. An update file made for the C firmware was refused: `error: fw image is for another
board, this is pico_rust`.

With `rescue` in both, a first form of it took the restart picotool makes for a watchdog's and went to the drive
at once, which is how the bootloader's count of starts came about. The count itself has not been seen to act: no
program has failed to come up since.

Not tested: the LED looked at, a power cut or a reset in the middle of an exchange, Windows and Linux as the
computer, a Pico W (its LED is on the radio chip, which this program does not start) or a Pico 2, and this
program's update file offered to the C firmware.
