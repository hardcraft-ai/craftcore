// SPDX-License-Identifier: Apache-2.0
//! Puts the board's memory/CHIP.x where the linker looks for it, and for a board with Wi-Fi fetches its radio chip's firmware,
//! and for one on a network gzips the console page.
use craftcore as _; // its SHA-256 is for the boards with Wi-Fi only
use std::{env, fs, path::PathBuf};

#[cfg(feature = "cyw43")]
#[path = "../hello-pico-w/firmware.rs"]
mod firmware;

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    #[cfg(feature = "net")]
    {
        // The console page the board serves at http://NAME.local/, gzipped
        let page = "../../console/index.html";
        println!("cargo:rerun-if-changed={page}");
        let gz = std::process::Command::new("gzip").args(["-9", "-n", "-c", page]).output().expect("gzip");
        assert!(gz.status.success(), "gzip {page}");
        fs::write(out.join("page.html.gz"), gz.stdout).unwrap();
    }
    if cfg!(feature = "esp") {
        return; // the linker's scripts are esp-hal's and the bootloader's crate's
    }
    // the chip whose flash and RAM it is, by the feature that names it or its board
    let chip = ["rp2040", "rp2350", "xiao_nrf52840", "nrf52dk", "stm32f042", "stm32f072", "stm32l432", "nucleo_g071rb", "nucleo_h563zi", "nucleo_wba55cg",
        "nucleo_wl33cc1", "max32657", "same51_cnano", "pic32cm_cnano", "efr32mg22", "efr32mg24", "simg301", "cc2652"]
        .into_iter()
        .find(|c| env::var_os(format!("CARGO_FEATURE_{}", c.to_uppercase())).is_some())
        .expect("choose the board: --features pico, for example");
    let memory = format!("memory/{chip}.x");
    fs::copy(&memory, out.join("memory.x")).unwrap();
    if cfg!(feature = "bare") {
        fs::write(out.join("device.x"), "/* no names for the interrupts: src/bare.rs has their table */\n").unwrap();
    }
    println!("cargo:rustc-link-search={}", out.display());
    println!("cargo:rerun-if-changed={memory}");
    #[cfg(feature = "cyw43")]
    {
        println!("cargo:rerun-if-changed=../hello-pico-w/firmware.rs");
        firmware::fetch(&out);
    }
}
