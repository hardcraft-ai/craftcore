# Rust in the browser

The IDE compiles a project whose program is `app/main.rs` with rustc itself, run as WebAssembly (WASI, one thread) in
the page. No server, and no special headers from the site.

- `cc/rustc.wasm.gz`: rustc with LLVM and lld in it, built by `build.sh` from the official sources with the patches in
  `patches/`. It makes programs for Arm Cortex-M only.
- `cc/rustc-esp.wasm.gz`: the same for Espressif's chips (`ESP=1 build.sh`), Xtensa and RISC-V, from Espressif's Rust and LLVM.
  Both cannot load procedural macros (WebAssembly has no `dlopen`), so the crates that need them are compiled beforehand.
- `cc/BOARD.rust.pack.gz`: made by `bundle.py`. [rust/craft](../../rust/craft) and everything under it (Embassy,
  craftcore) as `.rlib` files, the core library, the linker scripts and a Pico's update bootloader; for an ESP board
  ESP-IDF's bootloader and partition table, taken from the board's bundle for C. The libraries are
  compiled by the native twin of the browser's rustc: the same sources, or it does not read them.
- `cc/rust-TARGET-HASH.pack.gz`, `cc/rust-CHIP-HASH.pack.gz`: what the boards of one processor have alike, and those of one
  chip, in the same form; a board's bundle names them, and each is loaded once.
- `cc/rust-licenses.txt`, `cc/rustc-licenses.txt`, `cc/rustc-esp-licenses.txt`: the licences of what is in the bundles and in the compilers.
- `cc/rust.json`: the boards there is a bundle for. The IDE offers Rust for these, and for none when the file is not there.

A program has `core` and the crate `craft`; [hello](../../rust/craft/examples/hello.rs) is the example the IDE starts a
project from.

## What makes it small

The core library is built for the boards from the compiler's own sources, small rather than fast (`optimize_for_size`), and a
panic is a fault instead of a text that nobody reads (`-Cpanic=immediate-abort`): programs are about half of what they are
with Rust's ready-made core. The board starts again after either.

A first program loads the compiler and about 20 MB of libraries, a second kind of board 4 to 10 MB more. The libraries
have no documentation comments (`RUSTC_NO_DOCS`, a patch), no heap (`alloc`), and [rust/fixed](../../rust/fixed) in the
place of the crate of that name, which was a third of them.

## In CI

The workflow `webrustc` runs `build.sh` when it or a patch changes, and publishes each compiler and its native twin as a
pre-release named by its recipe's hash (`webrustc-…`, `webrustc-esp-…`). The workflow `console` takes them from there, makes the bundles, tests them
([tests/rust.mjs](../../tests/rust.mjs)) and puts them on the page.
