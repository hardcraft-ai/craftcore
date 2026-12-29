# craft

A Hardcraft device in a few lines of Rust: the program says what the device answers and what it does meanwhile, and this
crate has the rest (craftcore's line protocol on the board's USB port, firmware update, the watchdog, and the LED, button,
temperature and pins by the same names on every board). It is what the browser IDE's Rust projects are written against;
[examples/hello.rs](examples/hello.rs) is the one they start from.

Boards: `pico` (Raspberry Pi Pico), `pico_w` (Pico W) and `tiny2040` (Pimoroni Tiny 2040), as features. A Pico W's LED is on its
radio chip, whose firmware (Infineon's, 230 kB) the build fetches and the program carries.

```sh
cargo build --release --example hello --features pico
```

## Wi-Fi

On a Pico W, `++wifi NAME PASSWORD` over USB puts the board on a network; it is kept, sealed with a key made from the
board's id, and joined again after a restart. The board then answers at http://NAME.local/ (`++wifi` says the name) with
the console page, takes the same lines on TCP port 5025, and answers `++id` on UDP port 5025. From the network neither the
network's settings nor the firmware can be changed.

A program has the same network: `net()` gives the stack for its own sockets (four at a time) and name lookups, `ip()` the
address; both are `None` while the board is not on a network. [examples/get.rs](examples/get.rs) is a client.

About 70 kB of the 508 kB is left for the program itself. Bluetooth is not here yet.

## How it runs

The program lives behind the update bootloader ([boot-rp2040](../boot-rp2040), built with its feature `rescue`), whose
count of restarts it clears once it has run for ten seconds: a program that cannot get that far leaves the board in
BOOTSEL after its third start.

There are no Embassy tasks here, because `#[task]` is a procedural macro and the browser's compiler has none: a program's
futures run side by side with `join`.

Tried on a Tiny 2040 and a Pico W (USB port, commands, LED), and on an emulated RP2040, where the settings are kept over a
restart. Wi-Fi's tasks are those of [hello-pico-w](../hello-pico-w), tried there; here not yet on a board.
