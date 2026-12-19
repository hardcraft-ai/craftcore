# craftcore-store

Settings by name, kept in a few pages of a chip's flash: what a device remembers over a restart and over a firmware
update.

```rust
let mut store: Store<_> = Store::new(flash)?;       // at least two erase units of flash, all of them the store's
store.set_u32("blink", 250).await?;
let blink = store.get_u32("blink").await?;          // Some(250)
store.set("ssid", b"workshop").await?;
store.remove("ssid").await?;
```

A name is at most 16 bytes, a value at most 112 (`Store<_, N>` takes values of N - 16). The storing is
[sequential-storage](https://crates.io/crates/sequential-storage)'s: every new value is written after the previous
ones, a page is erased only when it is full of values that have been replaced, and a power cut leaves either the
old value or the new one. This crate gives it names, and takes the blocking flash of `embedded-storage` that a
chip's own flash is: for a stretch of flash shared with a bootloader, `Part` of [craftcore-boot](../craftcore-boot).

Things to know:

- **An empty value is no value.** Removing a setting stores an empty one, since not every flash can be written
  twice in one place.
- **`set_u32` writes only a number that differs** from the stored one. `set` always writes.
- **Nothing is encrypted.** A password stored here is readable by whoever reads the flash.
- `no_std`, no `unsafe`. Needs Rust 1.87, as sequential-storage does.

`cargo test` runs it on a flash in memory that refuses a word written twice, as an STM32's does
([tests/store.rs](tests/store.rs)): 5715 writes (5000 of a number, 715 of a short text) through three pages of 2 kB took 93 page erases.
