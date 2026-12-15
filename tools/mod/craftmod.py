#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compiles C sources into a module for ++insmod (common/mod.h).

    craftmod.py -o sht40.cmod --cc arm-none-eabi-gcc sht40.c -- -mcpu=cortex-m33 -mthumb … -Icommon

What follows -- goes to the compiler; the processor's options must be those of the program the module is for. Functions
the sources do not have (the program's, another module's) become calls through a place that the loader fills in.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

ABI = 1
LINK = """SECTIONS {
    .image 0 : { *(.text .text.*) *(.rodata .rodata.*) . = ALIGN(4); *(.data .data.*) . = ALIGN(4); }
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) . = ALIGN(4); }
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.eh_frame*) }
}
"""
R_ABS32, R_TARGET1 = 2, 38
RELATIVE = {3, 10, 30, 42, 102, 103}    # REL32, THM_CALL, THM_JUMP24, PREL31, THM_JUMP11, THM_JUMP8: move with the image


def stop(text):
    sys.exit(f"craftmod: {text}")


class Elf:
    def __init__(self, path):
        self.d = d = open(path, "rb").read()
        shoff, self.flags = struct.unpack_from("<II", d, 32)
        size, n, names = struct.unpack_from("<HHH", d, 46)
        self.s = [dict(zip(("name", "type", "flags", "addr", "off", "size", "link", "info", "align", "ent"),
                           struct.unpack_from("<10I", d, shoff + i * size))) for i in range(n)]
        for s in self.s:
            s["name"] = self.text(self.s[names]["off"] if isinstance(self.s[names]["name"], int) else self.names, s["name"])
            if not hasattr(self, "names"):
                self.names = self.s[names]["off"]
        self.symbols = []
        for s in self.s:
            if s["type"] == 2:
                for at in range(s["off"], s["off"] + s["size"], 16):
                    name, value, length, info, _, shndx = struct.unpack_from("<IIIBBH", d, at)
                    self.symbols.append((self.text(self.s[s["link"]]["off"], name), value, info >> 4, shndx))

    def text(self, base, at):
        return self.d[base + at:self.d.index(b"\0", base + at)].decode()

    def data(self, name):
        for s in self.s:
            if s["name"] == name:
                return s, self.d[s["off"]:s["off"] + s["size"]] if s["type"] != 8 else b""
        return None, b""

    def arch(self):
        """Tag_CPU_arch of the build attributes"""
        _, a = self.data(".ARM.attributes")
        at = a.index(b"aeabi\0") + 6 + 5                # past the file's tag and its length

        def number():
            nonlocal at
            v = shift = 0
            while True:
                b = a[at]
                at += 1
                v |= (b & 127) << shift
                shift += 7
                if b < 128:
                    return v
        while at < len(a):
            tag = number()
            if tag in (4, 5, 67):
                at = a.index(b"\0", at) + 1
            elif tag == 6:
                return number()
            else:
                number()
        stop("no processor in the compiled file")


def stubs(names, v6m):
    out = [".syntax unified", ".thumb"]
    for n in names:
        out += [f'.section .text.stub.{n},"ax",%progbits', ".balign 4", f".global {n}", f".type {n},%function",
                ".thumb_func", f"{n}:"]
        # v6-M cannot load the program counter from memory but through the stack
        out += ["push {r0, r1}", "ldr r0, [pc, #4]", "str r0, [sp, #4]", "pop {r0, pc}"] if v6m else ["ldr.w pc, [pc, #0]"]
        out += [f".global __imp_{n}", f"__imp_{n}:", ".word 0"]
    return "\n".join(out) + "\n"


def main():
    argv = sys.argv[1:]
    cut = argv.index("--") if "--" in argv else len(argv)
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("-o", required=True, metavar="FILE.cmod")
    p.add_argument("--cc", default="arm-none-eabi-gcc")
    p.add_argument("sources", nargs="+")
    a = p.parse_args(argv[:cut])
    flags = argv[cut + 1:]

    with tempfile.TemporaryDirectory() as t:
        def cc(*args):
            if subprocess.run([a.cc, *flags, *args]).returncode:
                sys.exit(1)
        objects = []
        for i, s in enumerate(a.sources):
            objects.append(os.path.join(t, f"{i}.o"))
            # -Os keeps addresses in words of their own, which the loader can correct; no split into movw and movt
            cc("-Os", "-std=gnu11", "-Wall", "-fno-common", "-ffunction-sections", "-fdata-sections", "-DCRAFT_LOADABLE",
               "-c", s, "-o", objects[-1])
        one, script, asm, out = (os.path.join(t, x) for x in ("one.o", "link.ld", "stubs.S", "out.elf"))
        cc("-r", "-nostdlib", *objects, "-lgcc", "-o", one)     # the compiler's own helpers go into the module
        rel = Elf(one)
        arch = rel.arch()
        wants = sorted({n for n, _, bind, shndx in rel.symbols if shndx == 0 and n and bind == 1})
        open(asm, "w").write(stubs(wants, arch in (11, 12, 16)))
        open(script, "w").write(LINK)
        cc("-nostdlib", "-nostartfiles", one, asm, f"-T{script}", "-Wl,--emit-relocs,--gc-sections,-ecraft_module",
           "-Wl,--no-warn-rwx-segments,--build-id=none", "-o", out)
        elf = Elf(out)

    section, image = elf.data(".image")
    bss, _ = elf.data(".bss")
    image += bytes(-len(image) % 4)
    places = {n: v for n, v, _, shndx in elf.symbols if shndx}
    if "craft_module" not in places:
        stop("no CRAFT_MODULE() in the sources")
    relocs = []
    for s in elf.s:
        if s["type"] != 9 or elf.s[s["info"]] is not section:
            continue
        for at in range(s["off"], s["off"] + s["size"], 8):
            place, info = struct.unpack_from("<II", elf.d, at)
            name, _, _, shndx = elf.symbols[info >> 8]
            if info & 255 in (R_ABS32, R_TARGET1):
                if shndx in (0, 0xfff1):
                    continue                                    # a plain number, or nothing
                if place % 4:
                    stop(f"an address at an odd place ({place:#x}, {name}): a packed struct?")
                relocs.append(place // 4)
            elif info & 255 not in RELATIVE:
                stop(f"relocation {info & 255} at {place:#x} ({name}): the loader cannot make it")
    if relocs and max(relocs) > 0xffff:
        stop("larger than 256 kB")
    relocs = struct.pack(f"<{len(relocs)}H", *relocs)
    count = len(relocs) // 2
    relocs += bytes(-len(relocs) % 4)
    imports = b""
    used = [n for n in wants if f"__imp_{n}" in places]
    for n in used:
        b = n.encode() + b"\0"
        imports += struct.pack("<I", places[f"__imp_{n}"]) + b + bytes(-len(b) % 4)
    head = struct.pack("<4sHBBIIIII", b"CMOD", ABI, arch, 1 if elf.flags & 0x400 else 0, len(image),
                       bss["size"] if bss else 0, count, len(imports), places["craft_module"])
    body = image + relocs + imports
    with open(a.o, "wb") as f:
        f.write(head + struct.pack("<I", zlib.crc32(head + body)) + body)
    print(f"{a.o}: {len(head) + 4 + len(body)} bytes: image {len(image)}, variables {bss['size'] if bss else 0}, "
          f"{count} addresses; calls {' '.join(used)}")


if __name__ == "__main__":
    main()
