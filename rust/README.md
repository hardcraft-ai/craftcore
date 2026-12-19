# craftcore in Rust

Rust is where craftcore goes on: new boards and new features are written here, and the C code in the rest of the
repository is the legacy path (the top [README](../README.md#rust-first) says why).

Firmware for a Hardcraft device written in Rust. A host cannot tell it from one built on the C craftcore: the same
line protocol, the same `++id`, `++ver`, `++fw`, `++led`, `++rst` and `++help`, the same name and serial number made
from the chip's unique id. The console and the IDE talk to it as they talk to any other device.

| | |
|---|---|
| [craftcore/](craftcore) | The crate: the line protocol, the commands every device answers, the device's names. `no_std`, no dependencies, no `unsafe`, no allocation. |
| [hello-lora-e5/](hello-lora-e5) | hello on a Seeed LoRa-E5 mini (STM32WLE5JC), on [Embassy](https://embassy.dev): the protocol on the board's USB serial port, a blinking LED, a LoRa packet on request. |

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

## Tests

`tests/run.sh` at the top of the repository feeds the same bytes (commands, plain lines, both line ends, ESC, lines
too long, text that is not UTF-8) to the C craftcore and to this crate, each with the same test device, and compares
every byte of what they answer. It needs `cargo`; `cargo test` in `craftcore/` runs the crate's own.

One difference is meant: a command line that is not UTF-8 is an unknown command here, where the C code hands its
bytes on.

## What is not here yet

The crate covers the line protocol and the identity. Still C only: the store of settings, the network links (USB,
TCP, Bluetooth), firmware update, and the in-browser compiler. They come here one by one, from crates that exist
where one does the job, and written for Rust and not translated: the hardware is reached through embedded-hal and
Embassy, not through a copy of `common/hal.h`, and a driver is an ordinary crate.

The browser compiles C today and is to compile Rust as well; until it does, a Rust device is built with `cargo` on a
computer. Modules loaded into a running device are C drivers compiled in the browser: what they become in Rust is
open.

The C platforms do not link the Rust crate, and there is no C interface to it: the two are kept in step by the test
above.
