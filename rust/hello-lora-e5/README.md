# hello on a LoRa-E5 mini, in Rust

craftcore's hello for a Seeed LoRa-E5 mini (STM32WLE5JC, 256 kB flash), on Embassy. The line protocol is on the
board's own USB serial port (115200 baud). Besides what every craftcore device answers:

| | |
|---|---|
| `++blink [ms]` | blink the red LED every ms milliseconds; 0 stops |
| `++lora TEXT` | send TEXT as one LoRa packet: 868.1 MHz, SF10, 125 kHz, 14 dBm, private sync word |
| any other line | answered with `hello, ` and the line |

`++lora` sends when asked and keeps no count: staying within the band's duty cycle (1 % at 868.1 MHz in Europe; a
packet of 15 bytes is on the air for a third of a second) is the sender's business.

## Build and install

Rust with the `thumbv7em-none-eabi` target (`rustup target add thumbv7em-none-eabi`) and
[probe-rs](https://probe.rs). A debug probe on the board's SWD pads, which are on its upper row: DIO, CLK, RST and
GND. A Pico with [probe-pico](../../examples/probe-pico) will do.

```sh
cargo run --release        # builds, writes the firmware through the probe, shows the log; Ctrl-C ends
```

With more than one probe on the machine, name yours: `PROBE_RS_PROBE=2e8a:000c cargo run --release`.

Then, on the board's serial port:

```
++id
hello-1a2b3c, serial 0123456789ABCDEF01234567, fw-rust-stm32wl 0.1.0
++lora hello from Rust
sent 15 bytes
```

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
- **The watchdog** runs from the start with four seconds to go, and is fed in the main loop.

## Tested

On a LoRa-E5 mini with a wire for an antenna, a Pico 2 W as the probe: the commands above over the serial port;
`++rst` and back; six `++lora` packets seen by a spectrum receiver on 868.0 to 868.1 MHz, some 50 dB over its floor,
none while the board was quiet. Not tested: that another LoRa radio reads the packets, receiving, the watchdog
restarting a hung program.
