#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boards' bundles for Rust in the browser: what rustc.wasm needs beside the user's main.rs.

    bundle.py BOARD... --rustc STAGE1/bin/rustc --sysroot SYSROOT --boot CHIP=BOOT.elf... -o DIR

rust/craft and everything under it, compiled for each board by the native twin of the browser's compiler (the same
sources, so that it reads these libraries), the core library, the linker scripts and the update bootloader. Writes
DIR/BOARD.rust.pack.gz in the format of tools/webcc/bundle.py: a gzip of a 4-byte length, a JSON description and the
files it names. What all the boards of one processor have alike goes into one file of its own, which their descriptions
name as "base" and the browser loads once.
"""
import argparse, glob, gzip, hashlib, json, os, re, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CRAFT = os.path.join(HERE, "../../rust/craft")
BOARDS = {
    "pico": dict(target="thumbv6m-none-eabi", chip="rp2040", name="pico_rust"),
    "pico_w": dict(target="thumbv6m-none-eabi", chip="rp2040", name="pico_w_rust"),
    "tiny2040": dict(target="thumbv6m-none-eabi", chip="rp2040", name="tiny2040_rust"),
    "pico2": dict(target="thumbv8m.main-none-eabihf", chip="rp2350", name="pico2_rust"),
    "pico2_w": dict(target="thumbv8m.main-none-eabihf", chip="rp2350", name="pico2_w_rust"),
}
# where the parts go, from the start of the flash: craftcore-boot's layouts RP2040_2M and RP2350_4M
FLASH = {
    "rp2040": {"state": [0x8000, 0x1000], "program": [0x10000, 0x7F000], "manifest": 0x8F000},
    "rp2350": {"state": [0x8000, 0x1000], "program": [0x10000, 0xFF000], "manifest": 0x10F000},
}

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("boards", nargs="+", choices=BOARDS, metavar="BOARD")
ap.add_argument("--rustc", required=True)
ap.add_argument("--sysroot", required=True)
ap.add_argument("--boot", required=True, action="append", metavar="CHIP=ELF", help="boot-rp2040's program for a chip, an ELF file")
ap.add_argument("-o", "--out", required=True)
a = ap.parse_args()
boots = dict(b.split("=", 1) for b in a.boot)

env = {k: v for k, v in os.environ.items() if k not in ("CARGO_ENCODED_RUSTFLAGS", "RUSTC_WRAPPER")}
env["RUSTC"] = os.path.abspath(a.rustc)
env["RUSTC_NO_DOCS"] = "1"   # the documentation comments stay out of the libraries
# Panics without their file names and lines, which nothing reads on a board and which take 25 kB on a Pico W: an
# option of compilers built from source. The linker's options are .cargo/config.toml's, which this variable replaces
env["RUSTFLAGS"] = "-Zlocation-detail=none -Clink-arg=--nmagic -Clink-arg=-Tlink.x"
env["CARGO_PROFILE_RELEASE_STRIP"] = "false"   # a compiler built from source has no rust-objcopy beside it


def read(path):
    with open(path, "rb") as f:
        return f.read()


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


def files_of(board):
    """The bundle's files, and where craft's own library is among them"""
    target, files, main = BOARDS[board]["target"], {}, None
    run = subprocess.run(["cargo", "build", "--release", "--locked", "--lib", "--target", target, "--features", board, "--message-format=json"],
                         cwd=CRAFT, env=env, stdout=subprocess.PIPE, text=True)
    if run.returncode:
        sys.exit(run.returncode)
    for line in run.stdout.splitlines():
        m = json.loads(line)
        if m["reason"] == "compiler-artifact":
            for f in m["filenames"]:
                if f.endswith(".rlib") and f"/{target}/" in f:   # not the host's: macros and build scripts
                    files["/deps/" + os.path.basename(f)] = read(f)
                    if m["target"]["name"] == "craft":
                        main = "/deps/" + os.path.basename(f)
        elif m["reason"] == "build-script-executed":
            for p in m["linked_paths"]:
                p = p.split("=", 1)[-1]
                for n in os.listdir(p) if f"/{target}/" in p else []:
                    if n in ("link.x", "device.x", "memory.x"):
                        files["/link/" + n] = read(os.path.join(p, n))
                    elif n.startswith("LICENSE"):   # the radio firmware's, which goes where the firmware does
                        files["/licenses/" + n] = read(os.path.join(p, n))
    assert main and all(f"/link/{n}" in files for n in ("link.x", "device.x", "memory.x")), (main, list(files))
    lib = f"lib/rustlib/{target}/lib"
    for n in sorted(os.listdir(f"{a.sysroot}/{lib}")):
        if n.endswith((".rlib", ".rmeta")) and not n.startswith("liballoc"):   # nothing here has a heap
            files[f"/sysroot/{lib}/{n}"] = read(f"{a.sysroot}/{lib}/{n}")
    boot = image(read(boots[BOARDS[board]["chip"]]))
    assert len(boot) <= 0x8000, len(boot)
    files["/boot.bin"] = boot
    files["/example/main.rs"] = read(os.path.join(CRAFT, "examples/hello.rs"))
    return files, main


def write(name, meta, files):
    at, blob = {}, bytearray()
    for n in sorted(files):
        at[n] = [len(blob), len(files[n])]
        blob.extend(files[n])
    head = json.dumps({**meta, "files": at}).encode()
    out = os.path.join(a.out, name)
    with open(out, "wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=9, mtime=0) as f:
        f.write(struct.pack("<I", len(head)) + head + bytes(blob))
    print(f"{out}: {os.path.getsize(out)} bytes, {len(files)} files")


os.makedirs(a.out, exist_ok=True)
version = re.search(r'^version = "(.+)"', read(os.path.join(CRAFT, "Cargo.toml")).decode(), re.M).group(1)
built = {b: files_of(b) for b in dict.fromkeys(a.boards)}
for old in glob.glob(os.path.join(a.out, "rust-*.pack.gz")):
    os.remove(old)
for target in sorted({BOARDS[b]["target"] for b in built}):
    boards = [b for b in built if BOARDS[b]["target"] == target]
    common = {}
    if len(boards) > 1:
        first = built[boards[0]][0]
        common = {n: d for n, d in first.items() if all(built[b][0].get(n) == d for b in boards)}
    base = None
    if common:
        # named by what is in it: a board's bundle never meets a base of another making
        digest = hashlib.sha256()
        for n in sorted(common):
            digest.update(n.encode() + b"\0" + hashlib.sha256(common[n]).digest())
        base = f"rust-{target}-{digest.hexdigest()[:12]}.pack.gz"
        write(base, {}, common)
    for name in boards:
        files, main = built[name]
        b = BOARDS[name]
        write(name + ".rust.pack.gz", {
            "board": name, "language": "rust", "source": "/example/main.rs", "chip": b["chip"], "version": version, "craftTarget": b["name"],
            **({"base": base} if base else {}),
            "flash": FLASH[b["chip"]],
            "rustflags": ["--edition", "2021", "--target", target, "-Copt-level=s", "-Cpanic=abort", "-Ccodegen-units=1", "-Zlocation-detail=none",
                          "-Clinker-flavor=ld.lld", "-Clinker=rust-lld", "-L", "dependency=/deps", "-L", "/link",
                          "--extern", f"craft={main}", "-Clink-arg=--nmagic", "-Clink-arg=-Tlink.x"],
        }, {n: d for n, d in files.items() if n not in common})


def licences():
    """Every library that goes into the bundles, with its licence's text: each text once"""
    crates, texts = {}, {}
    for b in built:
        m = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked", "--features", b, "--filter-platform", BOARDS[b]["target"]],
                                      cwd=CRAFT, env=env, stdout=subprocess.PIPE, check=True).stdout)
        nodes, todo, used = {n["id"]: n for n in m["resolve"]["nodes"]}, [m["resolve"]["root"]], set()
        while todo:
            i = todo.pop()
            if i not in used:
                used.add(i)
                todo += [d["pkg"] for d in nodes[i]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
        for c in m["packages"]:
            if c["id"] in used and c["source"]:
                crates[f"{c['name']} {c['version']}"] = c
    for name, c in sorted(crates.items()):
        folder = os.path.dirname(c["manifest_path"])
        for f in sorted(os.listdir(folder)):
            if re.match(r"(?i)(licen[cs]e|copying|notice|copyright|unlicense)", f) and os.path.isfile(os.path.join(folder, f)):
                texts.setdefault(read(os.path.join(folder, f)).decode(errors="replace").strip(), []).append(name)
    with open(os.path.join(a.out, "rust-licenses.txt"), "w") as f:
        f.write("The libraries in this site's bundles for Rust, and their licences\n\n")
        f.write("Rust's core library and compiler_builtins: MIT OR Apache-2.0, https://github.com/rust-lang/rust\n")
        for name, c in sorted(crates.items()):
            f.write(f"{name}: {c['license'] or 'see its text'}, {c['repository'] or 'https://crates.io/crates/' + c['name']}\n")
        for text, names in texts.items():
            f.write(f"\n{'=' * 100}\n{', '.join(names)}\n{'-' * 100}\n{text}\n")


licences()
# the boards that take Rust, for the IDE
with open(os.path.join(a.out, "rust.json"), "w") as f:
    json.dump(sorted(n[:-len(".rust.pack.gz")] for n in os.listdir(a.out) if n.endswith(".rust.pack.gz")), f)
