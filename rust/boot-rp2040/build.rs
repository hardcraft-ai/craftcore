// SPDX-License-Identifier: Apache-2.0
//! Puts the chip's memory.x where the linker looks for it.
use std::{env, fs, path::PathBuf};

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let memory = if cfg!(feature = "rp2350") { "memory-rp2350.x" } else { "memory-rp2040.x" };
    fs::copy(memory, out.join("memory.x")).unwrap();
    println!("cargo:rustc-link-search={}", out.display());
    println!("cargo:rerun-if-changed={memory}");
}
