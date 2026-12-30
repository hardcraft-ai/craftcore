# craft

A Hardcraft device in a few lines of Rust: the program says what the device answers and what it does meanwhile, and this
crate has the rest (craftcore's line protocol on the board's USB port, firmware update, the watchdog, and the LED, button,
temperature and pins by the same names on every board). It is what the browser IDE's Rust projects are written against;
[examples/hello.rs](examples/hello.rs) is the one they start from.

Boards: `pico` (Raspberry Pi Pico), `pico_w` (Pico W), `tiny2040` (Pimoroni Tiny 2040), `pico2` (Pico 2) and `pico2_w`
(Pico 2 W), as features. A Pico W's and a Pico 2 W's LED is on the radio chip, whose firmware (Infineon's, 230 kB) the build fetches and the program carries.

```sh
cargo build --release --example hello --features pico
cargo build --release --example hello --features pico2 --target thumbv8m.main-none-eabihf
```

## Wi-Fi

On a Pico W or a Pico 2 W, `++wifi NAME PASSWORD` over USB puts the board on a network; it is kept, sealed with a key made from the
board's id, and joined again after a restart. The board then answers at http://NAME.local/ (`++wifi` says the name) with
the console page, takes the same lines on TCP port 5025, and answers `++id` on UDP port 5025. From the network neither the
network's settings nor the firmware can be changed.

A program has the same network: `net()` gives the stack for its own sockets (four at a time) and name lookups, `ip()` the
address; both are `None` while the board is not on a network. [examples/get.rs](examples/get.rs) is a client.

About 70 kB of a Pico W's 508 kB is left for the program itself, 570 kB of a Pico 2 W's 1020 kB. Bluetooth is not here yet.

## How it runs

The program lives behind the update bootloader ([boot-rp2040](../boot-rp2040), built with its feature `rescue`), whose
count of restarts it clears once it has run for ten seconds: a program that cannot get that far leaves the board in
BOOTSEL after its third start.

There are no Embassy tasks here, because `#[task]` is a procedural macro and the browser's compiler has none: a program's
futures run side by side with `join`.

Tried on a Tiny 2040 (USB port, commands, LED), a Pico W (those, and Wi-Fi) and an emulated RP2040. The Pico 2's program was
started on an emulated RP2350 from its own boot ROM (USB port, commands, LED, button); neither RP2350 board nor a plain Pico
has been tried as such yet, and the Pico 2 W's radio not at all.
