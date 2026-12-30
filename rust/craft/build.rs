// SPDX-License-Identifier: Apache-2.0
//! Puts the chip's memory.x where the linker looks for it, and for a board with Wi-Fi fetches its radio chip's firmware and
//! gzips the console page.
use craftcore as _; // its SHA-256 is for the boards with Wi-Fi only
use std::{env, fs, path::PathBuf};

#[cfg(feature = "wifi")]
#[path = "../hello-pico-w/firmware.rs"]
mod firmware;

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let memory = if cfg!(feature = "rp2350") { "memory-rp2350.x" } else { "memory-rp2040.x" };
    fs::copy(memory, out.join("memory.x")).unwrap();
    println!("cargo:rustc-link-search={}", out.display());
    println!("cargo:rerun-if-changed={memory}");
    #[cfg(feature = "wifi")]
    {
        println!("cargo:rerun-if-changed=../hello-pico-w/firmware.rs");
        firmware::fetch(&out);
        // The console page the board serves at http://NAME.local/, gzipped
        let page = "../../console/index.html";
        println!("cargo:rerun-if-changed={page}");
        let gz = std::process::Command::new("gzip").args(["-9", "-n", "-c", page]).output().expect("gzip");
        assert!(gz.status.success(), "gzip {page}");
        fs::write(out.join("page.html.gz"), gz.stdout).unwrap();
    }
}
