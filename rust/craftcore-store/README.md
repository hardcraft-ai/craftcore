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
- **A plain value is readable** by whoever reads the flash. A password goes in sealed: below.
- `no_std`, no `unsafe`. Needs Rust 1.87, as sequential-storage does.

`cargo test` runs it on a flash in memory that refuses a word written twice, as an STM32's does
([tests/store.rs](tests/store.rs)): 5715 writes (5000 of a number, 715 of a short text) through three pages of 2 kB took 93 page erases.

## Sealed values

With the feature `seal`, a value is sealed before it goes into the flash: a network's password, a key.

```rust
// the key is made from the board's own id and a label: whose settings these are
let mut seal = Seal::new(&unique_id, "hello wifi", random);
store.set_sealed(&mut seal, "pass", b"correct horse battery staple").await?;
let pass = store.get_sealed(&seal, "pass").await?;      // Some(..), or Err(Fault::Seal) if it does not open
```

`random` is the chip's random number generator behind the trait `Random`, one function to write. A sealed value
takes 41 bytes more than a plain one, so at most 71 bytes with the usual working room: a WPA2 password is at most 63.

- **What it keeps out:** a copy of the flash shows no readable secret, and the copy means nothing in another board
  or to a firmware with another label. A sealed value that was changed, cut short, or moved under another name is
  refused (`Fault::Seal`), as is a plain value read as a sealed one.
- **What it does not:** this is no safe. A chip without a place for keys gives its unique id to whoever holds the
  board, and they can make the same key. The name of a setting is not hidden either, nor how long its value is.
- **The same value is not written again**, as with `set_u32`. A value stored again after another looks new in the
  flash: every sealing takes a new random nonce.
- The sealing is XChaCha20-Poly1305, from the RustCrypto project's
  [chacha20poly1305](https://crates.io/crates/chacha20poly1305); the key is the SHA-256 of the label and the id.
  In the hello for a LoRa-E5 mini it and the chip's random number driver made the program 8 kB larger.

`cargo test --features seal` adds [tests/seal.rs](tests/seal.rs): the password is not in the flash where a plain
value is; another board's id or another label does not open it; every single changed bit of a stored value, every
shortening and a move to another name are refused; nothing is stored when the generator fails.
