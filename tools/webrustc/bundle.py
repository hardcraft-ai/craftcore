#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""A board's bundle for Rust in the browser: what rustc.wasm needs beside the user's main.rs.

    bundle.py BOARD --rustc STAGE1/bin/rustc --sysroot SYSROOT --boot BOOT.elf -o DIR

rust/craft and everything under it, compiled for the board by the native twin of the browser's compiler (the same
sources, so that it reads these libraries), the core library, the linker scripts and the update bootloader. Writes
DIR/BOARD.rust.pack.gz in the format of tools/webcc/bundle.py: a gzip of a 4-byte length, a JSON description and the
files it names.
"""
import argparse, gzip, json, os, re, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CRAFT = os.path.join(HERE, "../../rust/craft")
BOARDS = {
    "pico": dict(target="thumbv6m-none-eabi", chip="rp2040", name="pico_rust"),
    "pico_w": dict(target="thumbv6m-none-eabi", chip="rp2040", name="pico_w_rust"),
    "tiny2040": dict(target="thumbv6m-none-eabi", chip="rp2040", name="tiny2040_rust"),
}

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("board", choices=BOARDS)
ap.add_argument("--rustc", required=True)
ap.add_argument("--sysroot", required=True)
ap.add_argument("--boot", required=True, help="boot-rp2040's program, an ELF file")
ap.add_argument("-o", "--out", required=True)
a = ap.parse_args()
b = BOARDS[a.board]

env = {k: v for k, v in os.environ.items() if k not in ("RUSTFLAGS", "RUSTC_WRAPPER")}
env["RUSTC"] = os.path.abspath(a.rustc)
# Panics without their file names and lines, which nothing reads on a board and which take 25 kB on a Pico W: an
# option of compilers built from source. The linker's options are .cargo/config.toml's, which this variable replaces
env["RUSTFLAGS"] = "-Zlocation-detail=none -Clink-arg=--nmagic -Clink-arg=-Tlink.x"
env["CARGO_PROFILE_RELEASE_STRIP"] = "false"   # a compiler built from source has no rust-objcopy beside it
run = subprocess.run(["cargo", "build", "--release", "--locked", "--lib", "--features", a.board, "--message-format=json"],
                     cwd=CRAFT, env=env, stdout=subprocess.PIPE, text=True)
if run.returncode:
    sys.exit(run.returncode)

files, blob = {}, bytearray()


def add(name, data):
    files[name] = [len(blob), len(data)]
    blob.extend(data)


def read(path):
    with open(path, "rb") as f:
        return f.read()


main, scripts = None, {}
for line in run.stdout.splitlines():
    m = json.loads(line)
    if m["reason"] == "compiler-artifact":
        for f in m["filenames"]:
            if f.endswith(".rlib") and f"/{b['target']}/" in f:   # not the host's: macros and build scripts
                add("/deps/" + os.path.basename(f), read(f))
                if m["target"]["name"] == "craft":
                    main = "/deps/" + os.path.basename(f)
    elif m["reason"] == "build-script-executed":
        for p in m["linked_paths"]:
            p = p.split("=", 1)[-1]
            for n in os.listdir(p) if f"/{b['target']}/" in p else []:
                if n in ("link.x", "device.x", "memory.x"):
                    scripts[n] = read(os.path.join(p, n))
                elif n.startswith("LICENSE"):   # the radio firmware's, which goes where the firmware does
                    add("/licenses/" + n, read(os.path.join(p, n)))
assert main and len(scripts) == 3, (main, list(scripts))
for n, data in scripts.items():
    add("/link/" + n, data)
lib = f"lib/rustlib/{b['target']}/lib"
for n in sorted(os.listdir(f"{a.sysroot}/{lib}")):
    if n.endswith((".rlib", ".rmeta")):
        add(f"/sysroot/{lib}/{n}", read(f"{a.sysroot}/{lib}/{n}"))


def image(elf):
    """What an ELF file puts into flash, from the start of it; gaps as erased flash is"""
    phoff, phsize, phnum = struct.unpack_from("<I", elf, 28)[0], *struct.unpack_from("<HH", elf, 42)
    out = bytearray()
    for i in range(phnum):
        kind, off, _, at, n = struct.unpack_from("<5I", elf, phoff + i * phsize)
        if kind == 1 and n and off:
            at -= 0x10000000
            out.extend(b"\xff" * (at + n - len(out)))
            out[at:at + n] = elf[off:off + n]
    return bytes(out)


boot = image(read(a.boot))
assert len(boot) <= 0x8000, len(boot)
add("/boot.bin", boot)
add("/example/main.rs", read(os.path.join(CRAFT, "examples/hello.rs")))
version = re.search(r'^version = "(.+)"', read(os.path.join(CRAFT, "Cargo.toml")).decode(), re.M).group(1)
meta = {
    "board": a.board, "language": "rust", "source": "/example/main.rs", "chip": b["chip"], "version": version, "craftTarget": b["name"],
    # where the parts go, from the start of the flash: craftcore-boot's layout RP2040_2M
    "flash": {"state": [0x8000, 0x1000], "program": [0x10000, 0x7F000], "manifest": 0x8F000},
    "rustflags": ["--edition", "2021", "--target", b["target"], "-Copt-level=s", "-Cpanic=abort", "-Ccodegen-units=1", "-Zlocation-detail=none",
                  "-Clinker-flavor=ld.lld", "-Clinker=rust-lld", "-L", "dependency=/deps", "-L", "/link",
                  "--extern", f"craft={main}", "-Clink-arg=--nmagic", "-Clink-arg=-Tlink.x"],
    "files": files,
}
head = json.dumps(meta).encode()
os.makedirs(a.out, exist_ok=True)
out = os.path.join(a.out, a.board + ".rust.pack.gz")
with open(out, "wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=9, mtime=0) as f:
    f.write(struct.pack("<I", len(head)) + head + bytes(blob))
# the boards that take Rust, for the IDE
with open(os.path.join(a.out, "rust.json"), "w") as f:
    json.dump(sorted(n[:-len(".rust.pack.gz")] for n in os.listdir(a.out) if n.endswith(".rust.pack.gz")), f)
print(f"{out}: {os.path.getsize(out)} bytes, {len(files)} files")
