# craftcore in Rust

Rust is where craftcore goes on: new boards and new features are written here, and the C code in the rest of the
repository is the legacy path (the top [README](../README.md#rust-first) says why).

Firmware for a Hardcraft device written in Rust. A host cannot tell it from one built on the C craftcore: the same
line protocol, the same `++id`, `++ver`, `++fw`, `++led`, `++up`, `++rst` and `++help`, the same name and serial number made
from the chip's unique id. The console and the IDE talk to it as they talk to any other device.

| | |
|---|---|
| [craftcore/](craftcore) | The crate: the line protocol, the commands every device answers, the device's names, firmware update over the protocol (`++fw`), the answering side of mDNS (`name.local`), and the web page's HTTP and WebSocket. `no_std`, no dependencies, no `unsafe`, no allocation. |
| [craftcore-boot/](craftcore-boot) | Firmware update on [Embassy's bootloader](https://docs.embassy.dev/embassy-boot), for any flash `embedded-storage` knows: what a bootloader calls, and what the firmware hands to craftcore. No `unsafe`. |
| [craftcore-store/](craftcore-store) | Settings by name in a few pages of flash, on [sequential-storage](https://crates.io/crates/sequential-storage): what a device remembers over a restart and an update, a secret among it sealed with a key of the board's own. No `unsafe`. |
| [boot-stm32wl/](boot-stm32wl) | The update bootloader for an STM32WL with 256 kB of flash: 5.6 kB of it. |
| [hello-lora-e5/](hello-lora-e5) | hello on a Seeed LoRa-E5 mini (STM32WLE5JC), on [Embassy](https://embassy.dev): the protocol on the board's USB serial port, a blinking LED, a LoRa packet on request, and its next version over `++fw`, and a setting it remembers. |
| [boot-rp2040/](boot-rp2040) | The update bootloader for an RP2040 with 2 MB of flash, such as a Raspberry Pi Pico, or an RP2350 with 4 MB, such as a Pico 2: 6 kB of it, the same forty lines. |
| [hello-pico/](hello-pico) | hello on a Raspberry Pi Pico (RP2040), on Embassy: the protocol on the Pico's own USB, as a serial port, its next version over `++fw` on that port, and a setting it remembers. |
| [hello-pico-w/](hello-pico-w) | hello on a Raspberry Pi Pico W, on Embassy and cyw43: the protocol on USB and over Wi-Fi (TCP 5025), the network's password sealed in the flash. |
| [fwpack/](fwpack) | On the computer: packs what cargo built into an update file. |

## A device

A firmware gives the crate a `Platform` (the chip's unique id, restart, the LED, firmware update) and a `Device` (the
commands and lines of its own), and feeds it the bytes of each link:

```rust
struct Hello;

impl Device for Hello {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        let Some(arg) = is_cmd(line, "greet") else { return false };
        let _ = writeln!(reply, "good day, {}", arg.unwrap_or("you"));
        true
    }
    async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
        reply.text("hello, ");
        reply.out(data);
        reply.text("\n");
    }
    fn help(&self) -> &str {
        "++greet [NAME]\n"
    }
}

let mut craft = Craft::new(INFO, board, Hello);
let mut input = Input::<512>::new(true);        // one per link; true: this link may change the device itself
loop {
    let c = next_byte().await;
    craft.feed(&mut input, c, &mut out).await;    // replies to a finished line go to `out`, a Sink
}
```

Handlers are `async`: one that needs time (a radio packet, a measurement) waits for it and answers when it is done,
as `++lora` does in [hello-lora-e5](hello-lora-e5/src/main.rs). Lines on a link are handled one at a time; bytes that
arrive meanwhile wait in the link's own buffer.

## Firmware update

`++fw` is the same on the wire as on a Pico built on the C craftcore: the same commands, the same replies, the same
update file, so [the tool that sends one](../fw-pico/tools/update.py) is the same too. What is behind it is not
translated from C. The exchange of the two programs, picking it up after a power cut, and the way back are
[embassy-boot](https://docs.embassy.dev/embassy-boot)'s; craftcore adds the protocol, the check of what was received
(the image is read back from flash and its SHA-256 compared before anything is asked of the bootloader), and the
trial: a new program that nobody confirms within five minutes restarts, and the bootloader brings the previous one
back.

```rust
// the firmware: two slots in the chip's flash, behind craftcore's Slots
let flash = RefCell::new(Flash::new_blocking(p.FLASH));
let mut update = Update::new(BootSlots::new(&flash, LAYOUT, &feed), INFO.fw, INFO.version, "lora_e5_mini");
update.start().await;
// in Platform::fw:   self.update.command(args, reply).await
// in the main loop:  if update.poll(now_ms) { restart }
```

```sh
cargo build --release                                   # in hello-lora-e5/
(cd ../fwpack && cargo run --release -- \
    ../hello-lora-e5/target/thumbv7em-none-eabi/release/hello-lora-e5 lora_e5_mini 0.2.1 ../hello-lora-e5/hello.fw)
python3 ../../fw-pico/tools/update.py /dev/ttyUSB0 hello.fw
```

A port to another chip is a [`Layout`](craftcore-boot/src/lib.rs) (where the bootloader's notes and the two slots
are), a bootloader of some forty lines like [boot-stm32wl](boot-stm32wl/src/main.rs), and the program linked to
start at slot A.

Only what changes need go over the line ([common/delta.h](../common/delta.h)): a host that has the file of the program
that runs (`update.py --from OLD.fw`, or a browser that sent it) asks `++fw base`, and sends the difference after
`++fw delta`. A program written with a probe since the last update is not the one slot A's manifest names; `++fw base`
checks that, and the whole image goes. On an ESP32 so does the first update after a program in C, which keeps no manifest.

On a Maker ESP32, hello with another greeting: 4.6 kB in 7.5 s, where its 620 kB take 92 s. On a
LoRa-E5 mini, hello-lora-e5 with another greeting: 1.1 kB in 5 s, where its 81 kB take 16 s; the bootloader's exchange
is 8 s either way. The receiver is 2.3 kB of its flash.

One thing differs from a Pico. After an update `++fw` shows slot B as empty, where a Pico names the previous version:
Embassy's bootloader leaves the previous program one page further on than an image is received to. It is there, and
it comes back if the new one is not confirmed.

## Settings

What a device must remember (a period, a network's name, a calibration) goes by name into
[craftcore-store](craftcore-store): some pages of the chip's flash that the layout keeps out of an update's way.

```rust
let mut store: Store<_> = Store::new(Part::new(&flash, LAYOUT.settings, &feed))?;
let blink = store.get_u32("blink").await?.unwrap_or(0);
store.set_u32("blink", 250).await?;         // written only if it is not 250 already
store.set("ssid", b"workshop").await?;       // any bytes, up to 112 of them
```

The storing is sequential-storage's: a new value is written after the old ones, a page is erased only when it is
full of values that have been replaced, and a power cut leaves the old value or the new one. In the test, three
pages of 2 kB took 5715 writes (a number 5000 times, a short text 715 times) in 93 page erases.

A secret (a network's password, a key) goes in sealed, with the crate's feature `seal`:

```rust
let mut seal = Seal::new(&unique_id, "hello wifi", random);     // random: the chip's generator
store.set_sealed(&mut seal, "pass", b"correct horse battery staple").await?;
let pass = store.get_sealed(&seal, "pass").await?;
```

The key is made from the board's unique id and the label, so a copy of the flash shows no readable secret and means
nothing in another board; a value that was changed or moved is refused. It is no safe: who holds the board can read
its id and make the key. The sealing is the RustCrypto project's XChaCha20-Poly1305.

## Tests

`tests/run.sh` at the top of the repository feeds the same bytes (commands, plain lines, both line ends, ESC, lines
too long, text that is not UTF-8) to the C craftcore and to this crate, each with the same test device, and compares
every byte of what they answer. It needs `cargo`; `cargo test` in `craftcore/` runs the crate's own, the `++fw`
commands on two slots in memory among them. It also sends differences made by the console's own code to this crate's
`++fw`, whole and damaged ones, as it does to the Pico's.

`cargo test` in `craftcore-boot/` takes images the whole way round on a flash in memory, with the bootloader's own
code doing the exchange: received, exchanged, on trial, confirmed; not confirmed and brought back; a second update
over a first. `cargo test` in `craftcore-store/` stores, replaces and removes settings on such a flash, one that
refuses a word written twice as an STM32's does, through thousands of writes and a restart, and with `--features
seal` seals values and tries to open them changed, moved and in another board. `tests/run.sh` runs both.

On a Maker ESP32 and a LoRa-E5 mini, differences that were damaged or made for another program were refused, a reset in the middle of one
left the program that ran and the next try went through, and a program received as a difference and not confirmed went back.

On a board, [hello-lora-e5/tools/cut.py](hello-lora-e5/tools/cut.py) resets the chip through the probe in the middle
of the bootloader's exchange, at many moments, and checks what comes up after each.

One difference is meant: a command line that is not UTF-8 is an unknown command here, where the C code hands its
bytes on.

## What is not here yet

The crates cover the line protocol, the identity, firmware update and settings, sealed ones too, and the links USB
([hello-pico](hello-pico)), Wi-Fi, TCP, mDNS, the device's web page and Bluetooth ([hello-pico-w](hello-pico-w)). Still C only: the
in-browser compiler. They come here one by one, from crates that exist where one does
the job, and written for Rust and not translated: the hardware is reached through embedded-hal and Embassy, not
through a copy of `common/hal.h`, and a driver is an ordinary crate.

The browser compiles C today and is to compile Rust as well; until it does, a Rust device is built with `cargo` on a
computer. Modules loaded into a running device are C drivers compiled in the browser: what they become in Rust is
open.

The C platforms do not link the Rust crate, and there is no C interface to it: the two are kept in step by the test
above.
