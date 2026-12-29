// SPDX-License-Identifier: Apache-2.0
//! Packs a firmware built with cargo into an update file for `++fw`.
//!
//!   fwpack ELF TARGET VERSION OUT.fw [OUT.bin]
//!
//! ELF is what cargo built (target/thumbv7em-none-eabi/release/hello-lora-e5), TARGET the board's name as the
//! firmware knows it (lora_e5_mini), VERSION what the image calls itself. OUT.fw is the 96-byte header (size, SHA-256,
//! version, target) and the image: what fw-pico/tools/update.py and the console send. OUT.bin, when asked for, is the
//! image alone, as it lies in flash from the program's first address.

use std::process::ExitCode;
use std::{env, fs};

use craftcore::fw::Manifest;
use craftcore::Sha256;

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    if args.len() < 4 || args.len() > 5 {
        eprintln!("usage: fwpack ELF TARGET VERSION OUT.fw [OUT.bin]");
        return ExitCode::from(2);
    }
    match pack(&args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("fwpack: {e}");
            ExitCode::FAILURE
        }
    }
}

fn pack(args: &[String]) -> Result<(), String> {
    let (target, version) = (&args[1], &args[2]);
    if target.len() > 15 || version.len() > 23 {
        return Err("the target takes at most 15 characters and the version 23".into());
    }
    let elf = fs::read(&args[0]).map_err(|e| format!("{}: {e}", args[0]))?;
    let (at, image) = image(&elf).map_err(|e| format!("{}: {e}", args[0]))?;
    let mut sum = Sha256::new();
    sum.update(&image);
    let manifest = Manifest::new(image.len() as u32, sum.finish(), version, target);
    let mut file = manifest.file_header().to_vec();
    file.extend_from_slice(&image);
    fs::write(&args[3], file).map_err(|e| format!("{}: {e}", args[3]))?;
    if let Some(bin) = args.get(4) {
        fs::write(bin, &image).map_err(|e| format!("{bin}: {e}"))?;
    }
    println!("{} bytes from {at:#010x} ({version}, {target}) -> {}", image.len(), args[3]);
    Ok(())
}

/// What a 32-bit little-endian ELF file loads into memory: the lowest address and the bytes from there on, the gaps
/// between its pieces as erased flash is.
fn image(elf: &[u8]) -> Result<(u32, Vec<u8>), &'static str> {
    const NOT: &str = "not a 32-bit little-endian ELF file";
    let word = |at: usize| elf.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]])).ok_or(NOT);
    let half = |at: usize| elf.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]) as usize).ok_or(NOT);
    if elf.get(..6) != Some(&[0x7f, b'E', b'L', b'F', 1, 1]) {
        return Err(NOT);
    }
    let (headers, size, count) = (word(0x1c)? as usize, half(0x2a)?, half(0x2c)?);
    let mut pieces = Vec::new();
    for i in 0..count {
        let h = headers + i * size;
        // A piece to load (type 1) that has bytes in the file: where they are, where they go, how many. One that
        // starts at the top of the file is the file's own headers, which a linker not told --nmagic lays out too
        let (kind, offset, address, bytes) = (word(h)?, word(h + 4)? as usize, word(h + 12)?, word(h + 16)? as usize);
        if kind == 1 && bytes > 0 && offset > 0 {
            pieces.push((address, elf.get(offset..offset + bytes).ok_or("cut short")?));
        }
    }
    let start = pieces.iter().map(|p| p.0).min().ok_or("nothing to load in it")?;
    let end = pieces.iter().map(|p| p.0 as usize + p.1.len()).max().unwrap_or(0);
    if end - start as usize > 16 << 20 {
        return Err("its pieces are megabytes apart: not one image");
    }
    let mut image = vec![0xff; end - start as usize];
    for (address, bytes) in pieces {
        image[(address - start) as usize..][..bytes.len()].copy_from_slice(bytes);
    }
    Ok((start, image))
}
