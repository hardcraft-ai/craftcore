# fwpack

Packs a firmware that cargo built into an update file for `++fw`, on the computer:

```sh
cargo run --release -- ELF TARGET VERSION OUT.fw [OUT.bin]
```

ELF is the file cargo made (`target/thumbv7em-none-eabi/release/hello-lora-e5`), TARGET the board's name as the
firmware knows it (`lora_e5_mini`: an image for another board is refused), VERSION what the image calls itself.
OUT.fw is a 96-byte header (size, SHA-256, version, target) and the image, the same file the C craftcore's tools make
for a Pico: [update.py](../../fw-pico/tools/update.py) sends it. OUT.bin, when asked for, is the image alone.

It reads the ELF file itself, so nothing but cargo is needed (no objcopy), and uses the SHA-256 and the header of
[craftcore](../craftcore) that the firmware checks with.
