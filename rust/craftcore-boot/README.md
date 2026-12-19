# craftcore-boot

craftcore's firmware update (`++fw`) on [Embassy's bootloader](https://docs.embassy.dev/embassy-boot), for any flash
that `embedded-storage` knows. embassy-boot exchanges two areas of flash page by page, goes on where it was if the
power fails in the middle, and brings the previous program back when the new one is not confirmed. This crate joins
it to craftcore on both sides of the restart:

- `prepare`: the one call of a bootloader before it starts the program ([boot-stm32wl](../boot-stm32wl/src/main.rs),
  [boot-rp2040](../boot-rp2040/src/main.rs));
- `BootSlots`: what the program hands to craftcore's `Update` ([hello-lora-e5](../hello-lora-e5/src/main.rs));
- `Layout`: where the bootloader's notes and the two slots are, which both read; `layout::STM32WL_256K` and
  `layout::RP2040_2M` are two;
- `Part`: an area of a flash that others use too, as a flash of its own, with a call to feed a watchdog at every
  read, write and erase.

`no_std`, no `unsafe`. Nothing here is specific to a chip: a port brings its flash driver and a `Layout`.

`cargo test` runs whole updates on a flash in memory, with embassy-boot's own code doing the exchange
([tests/exchange.rs](tests/exchange.rs)).
