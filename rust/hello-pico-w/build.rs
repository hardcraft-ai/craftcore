// SPDX-License-Identifier: Apache-2.0
//! Puts memory.x where the linker looks for it, gzips the console page, and fetches the radio chip's firmware.
use std::{env, fs, path::PathBuf, process::Command};

mod firmware;

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::copy("memory.x", out.join("memory.x")).unwrap();
    println!("cargo:rustc-link-search={}", out.display());
    println!("cargo:rerun-if-changed=memory.x");
    println!("cargo:rerun-if-changed=firmware.rs");

    // The console page the device serves at http://NAME.local/, gzipped as the C firmware has it
    let page = "../../console/index.html";
    println!("cargo:rerun-if-changed={page}");
    let gz = Command::new("gzip").args(["-9", "-n", "-c", page]).output().expect("gzip");
    assert!(gz.status.success(), "gzip {page}");
    fs::write(out.join("page.html.gz"), gz.stdout).unwrap();

    firmware::fetch(&out);
}
