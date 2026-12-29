# Rust in the browser

The IDE compiles a project whose program is `app/main.rs` with rustc itself, run as WebAssembly (WASI, one thread) in
the page. No server, and no special headers from the site.

- `cc/rustc.wasm.gz`: rustc with LLVM and lld in it, built from the official sources with a few patches. It cannot load
  procedural macros (WebAssembly has no `dlopen`), so the crates that need them are compiled beforehand.
- `cc/BOARD.rust.pack.gz`: made by `bundle.py`. [rust/craft](../../rust/craft) and everything under it (Embassy,
  craftcore) as `.rlib` files, the core library, the linker scripts and the update bootloader. The libraries are
  compiled by the native twin of the browser's rustc: the same sources, or it does not read them.
- `cc/rust.json`: the boards there is a bundle for. The IDE offers Rust for these, and for none when the file is not there.

A program has `core` and the crate `craft`; [hello](../../rust/craft/examples/hello.rs) is the example the IDE starts a
project from.
