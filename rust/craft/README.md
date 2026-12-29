# craft

A Hardcraft device in a few lines of Rust: the program says what the device answers and what it does meanwhile, and this
crate has the rest (craftcore's line protocol on the board's USB port, firmware update, the watchdog, and the LED, button,
temperature and pins by the same names on every board). It is what the browser IDE's Rust projects are written against;
[examples/hello.rs](examples/hello.rs) is the one they start from.

Boards: `pico` (Raspberry Pi Pico), `pico_w` (Pico W) and `tiny2040` (Pimoroni Tiny 2040), as features. A Pico W's LED is on its
radio chip, whose firmware (Infineon's, 230 kB) the build fetches and the program carries; Wi-Fi and Bluetooth are not here
yet.

```sh
cargo build --release --example hello --features pico
```

The program lives behind the update bootloader ([boot-rp2040](../boot-rp2040), built with its feature `rescue`), whose
count of restarts it clears once it has run for ten seconds: a program that cannot get that far leaves the board in
BOOTSEL after its third start.

There are no Embassy tasks here, because `#[task]` is a procedural macro and the browser's compiler has none: a program's
futures run side by side with `join`.

Tried on a Tiny 2040, and on an emulated RP2040 (USB port, commands, LED, pins). The Pico W not yet on a board.
