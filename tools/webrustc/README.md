# Rust in the browser

The IDE compiles a project whose program is `app/main.rs` with rustc itself, run as WebAssembly (WASI, one thread) in
the page. No server, and no special headers from the site.

- `cc/rustc.wasm.gz`: rustc with LLVM and lld in it, built by `build.sh` from the official sources with the patches in
  `patches/`. It makes programs for Arm Cortex-M only. It cannot load procedural macros (WebAssembly has no `dlopen`), so the crates that need them are compiled beforehand.
- `cc/BOARD.rust.pack.gz`: made by `bundle.py`. [rust/craft](../../rust/craft) and everything under it (Embassy,
  craftcore) as `.rlib` files, the core library, the linker scripts and the update bootloader. The libraries are
  compiled by the native twin of the browser's rustc: the same sources, or it does not read them.
- `cc/rust-TARGET-HASH.pack.gz`: what the boards of one processor have alike, most of it, in the same form; a board's
  bundle names it, and it is loaded once.
- `cc/rust-licenses.txt`, `cc/rustc-licenses.txt`: the licences of what is in the bundles and in the compiler.
- `cc/rust.json`: the boards there is a bundle for. The IDE offers Rust for these, and for none when the file is not there.

A program has `core` and the crate `craft`; [hello](../../rust/craft/examples/hello.rs) is the example the IDE starts a
project from.

## What makes it small

A first program loads the compiler and about 23 MB of libraries, a second kind of board 4 to 10 MB more. The libraries
have no documentation comments (`RUSTC_NO_DOCS`, a patch), no heap (`alloc`), and [rust/fixed](../../rust/fixed) in the
place of the crate of that name, which was a third of them.

## In CI

The workflow `webrustc` runs `build.sh` when it or a patch changes, and publishes the compiler and its native twin as a
pre-release named by the recipe's hash. The workflow `console` takes them from there, makes the bundles, tests them
([tests/rust.mjs](../../tests/rust.mjs)) and puts them on the page.
