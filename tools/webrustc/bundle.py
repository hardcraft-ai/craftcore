#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boards' bundles for Rust in the browser: what rustc.wasm needs beside the user's main.rs.

    bundle.py BOARD... --rustc STAGE1/bin/rustc --library RUST/library --linker rust-lld --boot CHIP=BOOT.elf... -o DIR
              [--esp-rustc ... --esp-library ... --esp-cc DIR]

rust/craft and everything under it, compiled for each board by the native twin of the browser's compiler (the same
sources, so that it reads these libraries), the linker scripts and, for the Picos, the update bootloader. The core
library is compiled too, from the compiler's own sources (--library): small rather than fast, and with panics that stop
the program and say nothing. That halves a program: Rust's own core fills a small STM32 by itself.
Writes DIR/BOARD.rust.pack.gz in the format of tools/webcc/bundle.py: a gzip of a 4-byte length, a JSON description and
the files it names. What all the boards of one processor have alike, and what those of one chip have, goes into files of
their own, which the boards' descriptions name in "base" and the browser loads once.

Espressif's chips have a compiler of their own (build.sh's ESP=1): its twin and its sources are given apart. Their
bootloader, partition table and image header are those of the same boards' bundles for C, in --esp-cc.
"""
import argparse, glob, gzip, hashlib, json, os, re, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CRAFT = os.path.join(HERE, "../../rust/craft")
V6, V7, V8 = "thumbv6m-none-eabi", "thumbv7em-none-eabihf", "thumbv8m.main-none-eabihf"
# chip: what console/webcc.js makes of the program, as in tools/webcc/bundle.py
BOARDS = {
    "pico": (V6, "rp2040"), "pico_w": (V6, "rp2040"), "tiny2040": (V6, "rp2040"),
    "pico2": (V8, "rp2350"), "pico2_w": (V8, "rp2350"),
    "xiao_nrf52840": (V7, "nrf52"), "nrf52dk": (V7, "nrf52"),
    "stm32f042": (V6, "stm32"), "stm32f072": (V6, "stm32"), "stm32l432": (V7, "stm32l4"),
    "nucleo_g071rb": (V6, "stm32g0"), "nucleo_h563zi": (V8, "stm32h5"), "nucleo_h563zi_net": (V8, "stm32h5"), "nucleo_wba55cg": (V8, "stm32wba"),
    "nucleo_wl33cc1": (V6, "stm32wl3"), "max32657": (V8, "max32"), "same51_cnano": (V7, "sam"), "pic32cm_cnano": (V6, "sam"),
    "efr32mg22": (V8, "efr32"), "efr32mg24": (V8, "efr32"), "simg301": (V8, "efr32"), "cc2652": (V7, "cc26x2"),
    "maker_esp32": ("xtensa-esp32-none-elf", "esp32"), "feather_esp32s3": ("xtensa-esp32s3-none-elf", "esp32s3"),
    "xiao_esp32c3": ("riscv32imc-unknown-none-elf", "esp32c3"), "xiao_esp32c6": ("riscv32imac-unknown-none-elf", "esp32c6"),
}
# what craft has nothing for on a board: the example goes without its command
WITHOUT = {"max32657": ["temp", "adc"], "same51_cnano": ["temp"], "pic32cm_cnano": ["temp"], "maker_esp32": ["temp"]}
# a board with ESP-IDF's bootloader goes by the name it has in C, so that ++fw can change the language too
BOARDS = {b: dict(target=t, chip=c, esp=c.startswith("esp"), name=b if c.startswith("esp") else b + "_rust") for b, (t, c) in BOARDS.items()}
# where the parts go on a board with the update bootloader, from the start of the flash: craftcore-boot's layouts
# RP2040_2M and RP2350_4M
FLASH = {
    "rp2040": {"state": [0x8000, 0x1000], "program": [0x10000, 0x7F000], "manifest": 0x8F000},
    "rp2350": {"state": [0x8000, 0x1000], "program": [0x10000, 0xFF000], "manifest": 0x10F000},
}

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("boards", nargs="+", choices=[*BOARDS, "all"], metavar="BOARD", help=f"all, or some of: {', '.join(BOARDS)}")
ap.add_argument("--rustc", required=True)
ap.add_argument("--library", required=True, help="the folder library/ of the sources that the compiler was built from")
ap.add_argument("--linker", required=True, help="rust-lld")
ap.add_argument("--boot", default=[], action="append", metavar="CHIP=ELF", help="boot-rp2040's program for a chip, an ELF file")
ap.add_argument("--esp-rustc", help="as --rustc, for Espressif's chips")
ap.add_argument("--esp-library", help="as --library, for Espressif's chips")
ap.add_argument("--esp-cc", help="the folder of the same boards' bundles for C (tools/webcc/bundle.py)")
ap.add_argument("-o", "--out", required=True)
a = ap.parse_args()
ESP = a.esp_rustc and a.esp_library and a.esp_cc
if "all" in a.boards:
    a.boards = [b for b in BOARDS if ESP or not BOARDS[b]["esp"]]
elif not ESP and any(BOARDS[b]["esp"] for b in a.boards):
    ap.error("Espressif's boards need --esp-rustc, --esp-library and --esp-cc")
boots = dict(b.split("=", 1) for b in a.boot)

# What the libraries and the browser's compiler both go by. Panics without their file names and lines, too: nothing
# reads them on a board. The linker's options are .cargo/config.toml's, which this variable replaces
PANIC = ["-Zlocation-detail=none", "-Cpanic=immediate-abort", "-Zunstable-options"]


def environment(rustc, library):
    env = {k: v for k, v in os.environ.items() if k not in ("CARGO_ENCODED_RUSTFLAGS", "RUSTC_WRAPPER")}
    env["RUSTC"] = os.path.abspath(rustc)
    env["RUSTC_NO_DOCS"] = "1"   # the documentation comments stay out of the libraries
    env["RUSTC_BOOTSTRAP"] = "1"   # -Zbuild-std, of any version of cargo
    env["__CARGO_TESTS_ONLY_SRC_ROOT"] = os.path.abspath(library)
    env["CARGO_ENCODED_RUSTFLAGS"] = "\x1f".join([*PANIC, "--cfg", 'feature="optimize_for_size"', f"-Clinker={os.path.abspath(a.linker)}",
                                                 "-Clink-arg=--nmagic", "-Clink-arg=-Tlink.x"])
    env["CARGO_PROFILE_RELEASE_STRIP"] = "false"   # a compiler built from source has no rust-objcopy beside it
    # esp-hal stops an ESP32 older than revision 3 at its start. C runs on them, and so does this: one core, no PSRAM
    env["ESP_HAL_CONFIG_MIN_CHIP_REVISION"] = "0"
    env["ESP_RADIO_CONFIG_WIFI_SOFTAP_SUPPORT"] = "false"   # 30 kB of a program: a board joins networks, and makes none
    return env


ENV = {False: environment(a.rustc, a.library), True: environment(a.esp_rustc, a.esp_library) if ESP else None}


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


def c_bundle(board):
    """What the board's bundle for C says of the image, and the files it is packed with: ESP-IDF's bootloader and partitions"""
    raw = gzip.decompress(read(os.path.join(a.esp_cc, board + ".pack.gz")))
    start = 4 + struct.unpack_from("<I", raw)[0]
    meta = json.loads(raw[4:start])
    files = {}
    for _, path in meta["esp"]["flash"]:
        at, size = meta["files"][path]
        files[path] = raw[start + at:start + at + size]
    return meta["esp"], files


def example(board):
    text = read(os.path.join(CRAFT, "examples/hello.rs")).decode()
    for command in WITHOUT.get(board, []):
        text, arms = re.subn(rf'^            "{command}" => .*?^            \}},\n', "", text, flags=re.M | re.S)
        text, said = re.subn(rf"  \+\+{command}\b( PIN)?", "", text)
        assert arms == said == 1, command
    return text.encode()


def files_of(board):
    """The bundle's files, and where craft's own library is among them"""
    target, esp, files, main = BOARDS[board]["target"], BOARDS[board]["esp"], {}, None
    env = ENV[esp]
    lib = f"/sysroot/lib/rustlib/{target}/lib/"
    run = subprocess.run(["cargo", "build", "--release", "--locked", "--lib", "-Zbuild-std=core,alloc" if esp else "-Zbuild-std=core", "--target", target, "--features", board, "--message-format=json"],
                         cwd=CRAFT, env=env, stdout=subprocess.PIPE, text=True)
    if run.returncode:
        sys.exit(run.returncode)
    for line in run.stdout.splitlines():
        m = json.loads(line)
        if m["reason"] == "compiler-artifact":
            for f in m["filenames"]:
                if f.endswith(".rlib") and f"/{target}/" in f:   # not the host's: macros and build scripts
                    own = m["manifest_path"].startswith(env["__CARGO_TESTS_ONLY_SRC_ROOT"] + "/")   # core and what is under it
                    files[(lib if own else "/deps/") + os.path.basename(f)] = read(f)
                    if m["target"]["name"] == "craft":
                        main = "/deps/" + os.path.basename(f)
        elif m["reason"] == "build-script-executed":
            for p in m["linked_paths"]:
                p = p.split("=", 1)[-1]
                for n in os.listdir(p) if f"/{target}/" in p or os.path.exists(p + "/device.x") else []:   # nrf-pac's is in its sources
                    if n in ("link.x", "device.x", "memory.x"):
                        files["/link/" + n] = read(os.path.join(p, n))
                    elif n.startswith("LICENSE"):   # the radio firmware's, which goes where the firmware does
                        files["/licenses/" + n] = read(os.path.join(p, n))
                for folder, _, names in os.walk(p) if esp and f"/{target}/" in p else []:   # esp-hal's scripts, some in folders: rom/NAME.ld
                    for n in names:
                        if n.endswith((".x", ".ld", ".a")):
                            path = os.path.join(folder, n)
                            at = "/link/" + os.path.relpath(path, p)
                            assert files.get(at) in (None, read(path)), at
                            files[at] = read(path)
    scripts = ("linkall.x", "memory.x") if esp else ("link.x", "device.x", "memory.x")
    assert main and all(f"/link/{n}" in files for n in scripts), (main, list(files))
    assert any(n.startswith(lib + "libcore-") for n in files), list(files)
    if BOARDS[board]["chip"] in FLASH:
        boot = image(read(boots[BOARDS[board]["chip"]]))
        assert len(boot) <= 0x8000, len(boot)
        files["/boot.bin"] = boot
    if esp:
        files.update(c_bundle(board)[1])
    files["/example/main.rs"] = example(board)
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
bases = {b: [] for b in built}
for key in ("target", "chip"):
    for value in sorted({BOARDS[b][key] for b in built}):
        boards = [b for b in built if BOARDS[b][key] == value]
        first = built[boards[0]][0]
        common = {n: d for n, d in first.items() if all(built[b][0].get(n) == d for b in boards)} if len(boards) > 1 else {}
        if not common:
            continue
        # named by what is in it: a board's bundle never meets a base of another making
        digest = hashlib.sha256()
        for n in sorted(common):
            digest.update(n.encode() + b"\0" + hashlib.sha256(common[n]).digest())
        base = f"rust-{value}-{digest.hexdigest()[:12]}.pack.gz"
        write(base, {}, common)
        for b in boards:
            bases[b].append(base)
            for n in common:
                del built[b][0][n]
for name, (files, main) in built.items():
    b = BOARDS[name]
    write(name + ".rust.pack.gz", {
        "board": name, "language": "rust", "source": "/example/main.rs", "chip": b["chip"], "version": version, "craftTarget": b["name"],
        "base": bases[name],
        **({"flash": FLASH[b["chip"]]} if b["chip"] in FLASH else {}),
        **({"compiler": "esp", "esp": c_bundle(name)[0]} if b["esp"] else {}),
        "rustflags": ["--edition", "2021", "--target", b["target"], "-Copt-level=s", *PANIC, "-Ccodegen-units=1",
                      "-Clinker-flavor=ld.lld", "-Clinker=rust-lld", "-L", "dependency=/deps", "-L", "/link",
                      "--extern", f"craft={main}",
                      *(["-Clink-arg=-Tlinkall.x", "-Clink-arg=--no-check-sections"] if b["esp"] else ["-Clink-arg=--nmagic", "-Clink-arg=-Tlink.x"])],
    }, files)


def licences():
    """Every library that goes into the bundles, with its licence's text: each text once"""
    crates, texts = {}, {}
    for b in built:
        m = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked", "--features", b, "--filter-platform", BOARDS[b]["target"]],
                                      cwd=CRAFT, env=ENV[BOARDS[b]["esp"]], stdout=subprocess.PIPE, check=True).stdout)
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
