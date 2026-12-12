# webcc: building firmware in the browser

The console's **Code** builds a device's `main.c` in the browser. Two things make that possible, both made here and
put on the console's site by CI.

**The compiler**: [build.sh](build.sh) builds LLVM's clang, ld.lld and llvm-objcopy for Arm only, as one WebAssembly
program for WASI (`llvm`, the tool chosen by the name it is run as). It is LLVM with the changes it needs to run under
WASI (YoWASP's branch) and two fixes of ours in [patches](patches). About 62 MB, 19 MB gzipped; a build takes an hour
or more. The [webcc workflow](../../.github/workflows/webcc.yml) builds it when the recipe changes and publishes it
as a pre-release named by the recipe's hash.

**A board's bundle**: [bundle.py](bundle.py) takes a finished build of a device (CMake and Ninja, gcc) and packs what
the browser needs to build one of its files again: the headers that file can include, every other object of the
firmware and the libraries (without debug sections), the linker script, the bootloader, and the compile and link
commands with paths of the bundle's own. The file the browser builds is linked last of the objects, so that a change
in it moves as little of the program as possible. About 1.1 MB gzipped for an EFR32MG22, 1.5 MB for a Pico or Pico 2, 3.5 MB for a Pico W or Pico 2 W. Linker scripts that
`INCLUDE` others (the SDK's RP2350 ones include the flash size the build writes) come along with them.

```sh
sh tools/webcc/build.sh ~/webcc                     # once
python3 tools/webcc/bundle.py examples/hello/build-pico_w --target hello --board pico_w --webcc ~/webcc --out site/cc
gzip -9 -c ~/webcc/wasm/bin/llvm > site/cc/llvm.wasm.gz
```

In the browser, [console/webcc.js](../../console/webcc.js) runs the program in a worker with a WASI of its own (files
in memory, nothing else), compiles and links, takes the program out of the ELF file as `objcopy -O binary` does, and
packs it as [fwimage.py](../../fw-pico/tools/fwimage.py) does: the same bytes. A first build after loading takes well
under a second, the next ones about 0.2 s.

C only: the C++ library is left out of the bundle.
