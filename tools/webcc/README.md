# webcc: building firmware in the browser

The console's **Code** builds a device's `main.c` in the browser. Two things make that possible, both made here and
put on the console's site by CI.

**The compiler**: [build.sh](build.sh) builds LLVM's clang, ld.lld and llvm-objcopy for Arm only, as one WebAssembly
program for WASI (`llvm`, the tool chosen by the name it is run as). It is LLVM with the changes it needs to run under
WASI (YoWASP's branch) and fixes of ours in [patches](patches). About 62 MB, 19 MB gzipped; a build takes an hour
or more. `ESP=1` builds the same for Espressif's chips instead, into `wasm-esp` (about 70 MB): RISC-V for the ESP32-C3
and C6, and Xtensa for the ESP32 and S3, with Xtensa in ld.lld from an LLVM pull request not merged yet, fetched and
checked by hash. Our patches make that work with what ESP-IDF builds with GCC: clang takes `-mcpu=esp32` and
`esp32s3` (register windows, as ESP-IDF calls), constant pools go where an L32R reaches them, and ld.lld takes the
radio libraries' older relocations and makes GNU's expandable calls direct, as GNU ld does.

Tried with ESP-IDF 5.5.7's hello for all four chips: main.c compiled by this clang, the rest as GCC built it, all
linked by this ld.lld. Differences from GNU ld that a bundle has to take care of: a number assigned to `.` inside an
output section is an offset for GNU ld and an address for ld.lld (the linker scripts are rewritten); ld.lld keeps
the C++ library's destructor tables, which GNU ld's garbage collection drops (they are discarded); GNU ld lets
sections overlap that ESP-IDF overlaps on purpose (`--no-check-sections`); and without GNU's relaxation an Xtensa
program is larger: an ESP32-S3's hello 128 kB more code in flash and 14 kB more in IRAM. On a Cytron Maker ESP32
the result started, answered, read the ADC and scanned with Wi-Fi. The [webcc workflow](../../.github/workflows/webcc.yml) builds it when the recipe changes and publishes it
as a pre-release named by the recipe's hash.

**A board's bundle**: [bundle.py](bundle.py) takes a finished build of a device (CMake and Ninja, gcc) and packs what
the browser needs to build one of its files again: the headers that file can include, every other object of the
firmware and the libraries (without debug sections), the linker script, the bootloader, and the compile and link
commands with paths of the bundle's own. The file the browser builds is linked last of the objects, so that a change
in it moves as little of the program as possible. About 1.1 MB gzipped for an EFR32MG22, 1.5 MB for a Pico or Pico 2, 3.5 MB for a Pico W or Pico 2 W. Linker scripts that
`INCLUDE` others (the SDK's RP2350 ones include the flash size the build writes) come along with them.

An ESP-IDF build makes a bundle of its own kind: the browser's objects stand in for the archive of the component
that has the file (`main`, which must hold that file alone), the linker scripts are rewritten as above, only the
members of libstdc++ that GCC's link took come along (ESP-IDF's NVS is C++, the browser's code is not), and so do the
image header ESP-IDF's build wrote and the bootloader, partition table and OTA data. About 7 MB gzipped for an
ESP32 or ESP32-S3, 9 to 10 MB for an ESP32-C3 or C6: most of it ESP-IDF's libraries and the C library.

```sh
sh tools/webcc/build.sh ~/webcc                     # once; ESP=1 sh tools/webcc/build.sh ~/webcc for the ESP chips
python3 tools/webcc/bundle.py examples/hello/build-pico_w --target hello --board pico_w --webcc ~/webcc --out site/cc
python3 tools/webcc/bundle.py build-maker_esp32 --target hello --source ../hello/main.c --board maker_esp32 --webcc ~/webcc --out site/cc
gzip -9 -c ~/webcc/wasm/bin/llvm > site/cc/llvm.wasm.gz
gzip -9 -c ~/webcc/wasm-esp/bin/llvm > site/cc/llvm-esp.wasm.gz
```

In the browser, [console/webcc.js](../../console/webcc.js) runs the program in a worker with a WASI of its own (files
in memory, nothing else), compiles and links, takes the program out of the ELF file as `objcopy -O binary` does, and
packs it as [fwimage.py](../../fw-pico/tools/fwimage.py) does: the same bytes. A first build after loading takes well
under a second, the next ones about 0.2 s.

For an ESP32 it makes the program's image as esptool's `elf2image` does (the sections in flash each at their offset in
a 64 kB page, the gaps filled with RAM sections, the checksum, the ELF file's SHA-256 in the program's description,
the image's own SHA-256), then the `.fw` for `++fw` and the `-full.bin` as
[pack.py](../../fw-esp32/tools/pack.py) does. For all four chips' hello the image is byte for byte what esptool makes
of the same ELF file, and the `.fw` and `-full.bin` what pack.py makes; compiling takes about 0.4 s and linking
0.3 to 0.4 s. A program built so for the Maker ESP32 went onto it over `++fw` (install.js), answered and was confirmed.

C only: the C++ library is left out of the bundle (for an ESP32, all but what ESP-IDF's own C++ needs).
