# craftcore in Rust

Rust is where craftcore goes on: new boards and new features are written here, and the C code in the rest of the
repository is the legacy path (the top [README](../README.md#rust-first) says why).

Firmware for a Hardcraft device written in Rust. A host cannot tell it from one built on the C craftcore: the same
line protocol, the same `++id`, `++ver`, `++fw`, `++led`, `++rst` and `++help`, the same name and serial number made
from the chip's unique id. The console and the IDE talk to it as they talk to any other device.

| | |
|---|---|
| [craftcore/](craftcore) | The crate: the line protocol, the commands every device answers, the device's names, and firmware update over the protocol (`++fw`). `no_std`, no dependencies, no `unsafe`, no allocation. |
| [craftcore-boot/](craftcore-boot) | Firmware update on [Embassy's bootloader](https://docs.embassy.dev/embassy-boot), for any flash `embedded-storage` knows: what a bootloader calls, and what the firmware hands to craftcore. No `unsafe`. |
| [boot-stm32wl/](boot-stm32wl) | The update bootloader for an STM32WL with 256 kB of flash: 5.6 kB of it. |
| [hello-lora-e5/](hello-lora-e5) | hello on a Seeed LoRa-E5 mini (STM32WLE5JC), on [Embassy](https://embassy.dev): the protocol on the board's USB serial port, a blinking LED, a LoRa packet on request, and its next version over `++fw`. |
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
cargo run --release --manifest-path ../fwpack/Cargo.toml -- \
    target/thumbv7em-none-eabi/release/hello-lora-e5 lora_e5_mini 0.2.1 hello.fw
python3 ../../fw-pico/tools/update.py /dev/ttyUSB0 hello.fw
```

A port to another chip is a [`Layout`](craftcore-boot/src/lib.rs) (where the bootloader's notes and the two slots
are), a bootloader of some forty lines like [boot-stm32wl](boot-stm32wl/src/main.rs), and the program linked to
start at slot A.

One thing differs from a Pico. After an update `++fw` shows slot B as empty, where a Pico names the previous version:
Embassy's bootloader leaves the previous program one page further on than an image is received to. It is there, and
it comes back if the new one is not confirmed.

## Tests

`tests/run.sh` at the top of the repository feeds the same bytes (commands, plain lines, both line ends, ESC, lines
too long, text that is not UTF-8) to the C craftcore and to this crate, each with the same test device, and compares
every byte of what they answer. It needs `cargo`; `cargo test` in `craftcore/` runs the crate's own, the `++fw`
commands on two slots in memory among them.

`cargo test` in `craftcore-boot/` takes images the whole way round on a flash in memory, with the bootloader's own
code doing the exchange: received, exchanged, on trial, confirmed; not confirmed and brought back; a second update
over a first. `tests/run.sh` runs it too.

One difference is meant: a command line that is not UTF-8 is an unknown command here, where the C code hands its
bytes on.

## What is not here yet

The crates cover the line protocol, the identity and firmware update. Still C only: the store of settings, the
network links (USB, TCP, Bluetooth), and the in-browser compiler. They come here one by one, from crates that exist
where one does the job, and written for Rust and not translated: the hardware is reached through embedded-hal and
Embassy, not through a copy of `common/hal.h`, and a driver is an ordinary crate.

The browser compiles C today and is to compile Rust as well; until it does, a Rust device is built with `cargo` on a
computer. Modules loaded into a running device are C drivers compiled in the browser: what they become in Rust is
open.

The C platforms do not link the Rust crate, and there is no C interface to it: the two are kept in step by the test
above.
