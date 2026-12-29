// SPDX-License-Identifier: Apache-2.0
//! Puts memory.x where the linker looks for it, and for a Pico W fetches its radio chip's firmware.
use craftcore as _; // its SHA-256 is for the Pico W only
use std::{env, fs, path::PathBuf};

#[cfg(feature = "pico_w")]
#[path = "../hello-pico-w/firmware.rs"]
mod firmware;

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::copy("memory.x", out.join("memory.x")).unwrap();
    println!("cargo:rustc-link-search={}", out.display());
    println!("cargo:rerun-if-changed=memory.x");
    #[cfg(feature = "pico_w")]
    {
        println!("cargo:rerun-if-changed=../hello-pico-w/firmware.rs");
        firmware::fetch(&out);
    }
}
