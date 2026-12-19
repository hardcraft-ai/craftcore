# hello on a Raspberry Pi Pico, in Rust

craftcore's hello for a Raspberry Pi Pico (RP2040), on [Embassy](https://embassy.dev). The line protocol is on the
Pico's own USB, as a serial port: no adapter and no probe. Besides what every craftcore device answers:

| | |
|---|---|
| `++blink [ms]` | blink the LED every ms milliseconds; 0 stops |
| `++bootsel` | restart into the Pico's own USB drive (BOOTSEL), to put another program on it |
| any other line | answered with `hello, ` and the line |

This is craftcore's first link in Rust that is not a UART: USB from [embassy-usb](https://crates.io/crates/embassy-usb),
one serial port (CDC ACM). The program is 22 kB.

## Build and install

Rust with the target `thumbv6m-none-eabi` (`rustup target add thumbv6m-none-eabi`) and
[picotool](https://github.com/raspberrypi/picotool).

Hold the Pico's BOOTSEL button while plugging it in, then:

```sh
cargo run --release
```

picotool writes the program, checks it and starts it. From then on the button is not needed: `++bootsel`, or
anything that sets the port's speed to 1200 baud, brings the drive back.

```
$ screen /dev/ttyACM0
++id
hello-1a2b3c, serial E660123456789ABC, fw-rust-pico 0.1.0
world
hello, world
```

## Things to know

- The serial number is the unique id of the Pico's flash chip, as in the C firmware: the same board has the same
  name and number whichever of the two runs on it. USB gives the same number as the port's serial number.
- The port has the USB ids of the Pico SDK's own serial port (2e8a:000a), so a computer and the console treat it as
  they treat a Pico with the C firmware.
- The watchdog runs from the start, with four seconds. The main loop comes round twice a second at least.
- A reply the computer does not take within half a second is dropped: a port nobody reads does not stop the device.
- A line is at most 511 bytes; the rest of a longer one is dropped.
- No firmware update over `++fw` and no settings kept in flash yet: `++blink` lasts until the next restart.
- The feature `rescue` (`cargo run --release --features rescue`) is for trying a program on a Pico nobody is near:
  a panic, or 15 seconds in which no computer has taken the device into use, or the third start in a row that none
  did, goes to the boot ROM's drive instead of leaving a board that needs its button pressed.

## Tested

On a Pico, from a Mac: `++id` gave the name and serial number the C firmware gives on the same board, and the port's
USB serial number was the same. Lines whose replies are 64, 65, 128, 192, 408 and 512 bytes came back whole (a
reply that fills its last USB packet needs an empty one after it); a line of 600 bytes was answered cut at 511.
`++blink 3000` still answered 3000 after 12 seconds with nothing sent, so the watchdog had not restarted it. After
`++rst` the port was back and answering in 0.8 s. Setting the port to 1200 baud brought the drive up in 1.7 s;
`++bootsel` did the same. In the browser [console](../../console) (Chrome): named, its commands as buttons from
`++help`, lines answered.

Not tested: the LED looked at, Windows and Linux as the computer, a Pico W (its LED is on the radio chip, which
this program does not start) or a Pico 2, and `rescue` as it is now: an earlier form of it took the restart picotool
makes for a watchdog's and went to the drive at once, which is how the present count of starts came about.
