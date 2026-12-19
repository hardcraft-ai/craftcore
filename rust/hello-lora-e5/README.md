# hello on a LoRa-E5 mini, in Rust

craftcore's hello for a Seeed LoRa-E5 mini (STM32WLE5JC, 256 kB flash), on Embassy. The line protocol is on the
board's own USB serial port (115200 baud). Besides what every craftcore device answers:

| | |
|---|---|
| `++blink [ms]` | blink the red LED every ms milliseconds; 0 stops. Remembered over a restart and a firmware update |
| `++lora TEXT` | send TEXT as one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm, private sync word |
| `++secret [TEXT \| off]` | keep TEXT (at most 64 bytes) sealed in the flash, as a network's password is kept. Alone it says `none` or `kept, 17 bytes`, never the text |
| any other line | answered with `hello, ` and the line |

`++secret` is there to show a sealed setting at work ([craftcore-store](../craftcore-store)): the key is made from
this chip's unique id, the nonce comes from the chip's random number generator, and nothing uses the text.

`++lora` sends when asked and keeps no count: staying within the band's duty cycle (1 % at 868.1 MHz in Europe; a
packet of 15 bytes is on the air for a third of a second) is the sender's business.

## Build and install

Rust with the `thumbv7em-none-eabi` target (`rustup target add thumbv7em-none-eabi`) and
[probe-rs](https://probe.rs). A debug probe on the board's SWD pads, which are on its upper row: DIO, CLK, RST and
GND. A Pico with [probe-pico](../../examples/probe-pico) will do.

The program lives behind the update bootloader, which goes in first, once per board
([boot-stm32wl](../boot-stm32wl), where the flash layout is too):

```sh
(cd ../boot-stm32wl && cargo build --release &&
    probe-rs download --chip STM32WLE5JC target/thumbv7em-none-eabi/release/boot-stm32wl)
cargo run --release        # builds, writes the firmware through the probe, shows the log; Ctrl-C ends
```

With more than one probe on the machine, name yours: `PROBE_RS_PROBE=2e8a:000c cargo run --release`.

Then, on the board's serial port:

```
++id
hello-1a2b3c, serial 0123456789ABCDEF01234567, fw-rust-stm32wl 0.3.0
++lora hello from Rust
sent 15 bytes
++fw
fw-rust-stm32wl 0.3.0 (lora_e5_mini), boot 0.1.0, normal, slot B: empty
```

## The next version, over the serial port

No probe needed from here on. Give the program a new version in Cargo.toml, build it, pack it and send it:

```sh
cargo build --release
(cd ../fwpack && cargo run --release -- \
    ../hello-lora-e5/target/thumbv7em-none-eabi/release/hello-lora-e5 lora_e5_mini 0.2.1 ../hello-lora-e5/hello.fw)
python3 ../../fw-pico/tools/update.py /dev/ttyUSB0 hello.fw
```

```
adapter: hello-1a2b3c, serial 0123456789ABCDEF01234567, fw-rust-stm32wl 0.2.0
before:  fw-rust-stm32wl 0.2.0 (lora_e5_mini), boot 0.1.0, normal, slot B: empty
sent 59392 bytes in 10.7 s
back after 8.1 s: hello-1a2b3c, serial 0123456789ABCDEF01234567, fw-rust-stm32wl 0.2.1
after:   fw-rust-stm32wl 0.2.1 (lora_e5_mini), boot 0.1.0, trial 298 s left, slot B: empty
ok confirmed | fw-rust-stm32wl 0.2.1 (lora_e5_mini), boot 0.1.0, confirmed, slot B: empty
slots:   A ok 0.2.1, B no manifest
```

The image is checked on the board before anything is exchanged, the new program runs on trial, and the tool
confirms it once it answers with the new version. A program that does not come up, or that nobody confirms within
five minutes, is exchanged back at the next restart. The six seconds of silence after `++fw install` are the
exchange: all 114 kB of both slots, whatever the program's size.

## Things to know

- **A new or erased chip.** An STM32WL notes at power-on that its flash is empty and starts its ROM bootloader, and
  keeps doing so at every reset until power is cycled. After the first install into an empty chip, unplug it once.
- **The module's own firmware.** A LoRa-E5 comes with Seeed's AT command firmware, read-protected. Removing the
  protection erases it for good; it cannot be read out first.
- **`++rst` and the debugger.** probe-rs sets the chip to stop at every reset unless told `--no-catch-reset`, and
  the setting stays after probe-rs has ended: `++rst` then leaves the chip stopped until power is cycled.
  `.cargo/config.toml` here passes the option.
- **The radio.** The module's 32 MHz oscillator is fed from the radio's DIO3 (1.7 V), only the high power output is
  wired, and the antenna switch is on PA4 (high to receive) and PA5 (high to transmit). The processor runs from its
  own 4 MHz oscillator; the radio starts the crystal oscillator when it needs it.
- **The watchdog** runs from the bootloader on; the program gives it four seconds, and feeds it in the main loop and
  at every piece of flash read or written during an update.
- **Writing the program with a probe while it is on trial** leaves the bootloader's note in place: at the next
  restart it exchanges the slots back, and the program just written goes to slot B. Confirm first (`++fw confirm`),
  or erase the chip and start over.
- **After writing the program with a probe, `++fw verify` calls slot A damaged**, if an update had been there before:
  the note of what the slot holds is still the previous program's. The next update writes a new one.
- **The linker needs `--nmagic`** (`.cargo/config.toml` passes it). Without it the linker lays the file's own
  headers out as a piece to load, at 0x08000000, and a probe that writes the file would write them over the
  bootloader.

## Tested

On a LoRa-E5 mini with a wire for an antenna, a Pico 2 W as the probe: the commands above over the serial port;
`++rst` and back; `++lora` packets seen by a spectrum receiver on 868.0 to 868.1 MHz, some 40 dB over its floor,
none while the board was quiet.

Firmware update, on the same board, erased first: the bootloader and version 0.2.0 written with the probe; 0.2.1
sent with `update.py` as it is (59 kB in 10.7 s, back after 8 s, on trial, confirmed, slot A checked against its
SHA-256); 0.2.2 sent and left unconfirmed: five minutes later the board restarted by itself and answered as 0.2.1,
"reverted", with 0.2.2 whole in slot B; `++fw verify` of both slots in 2.2 s; `cargo run --release` over the
updated board, its log shown through the bootloader.

Settings (0.3.0, which went onto the board over `++fw`): `++blink 250`, then `++rst`, then two more updates: `++blink`
answered 250 after each.

A sealed setting (0.4.0, 78 kB, over `++fw`): `++secret` with a text of 17 bytes, then `kept, 17 bytes`, the same
after `++rst`; 64 bytes kept and 65 refused. The settings' pages read out through the probe held the name `secret`
three times, once for each text stored, each with another nonce, and none of the texts.

Not tested: a sealed setting copied into another board (the tests on the computer do that), that another LoRa radio
reads the packets, receiving, the watchdog restarting a hung program, a power cut in the middle of an exchange, an
update sent from the browser console.
