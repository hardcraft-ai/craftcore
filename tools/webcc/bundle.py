#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Packs what the console needs to build a device's main.c in the browser, from a finished build of that device.

    python3 tools/webcc/bundle.py BUILD --target hello --source main.c --board pico_w --webcc WORKDIR --out DIR

BUILD is a configured and built CMake folder (Ninja) of a craftcore device, TARGET its firmware, SOURCE the one file
the browser compiles in place of the one there (the editor's starting text). WORKDIR is where tools/webcc/build.sh
built the WebAssembly toolchain, for clang's own headers (wasm-esp, the ESP build of it, for an ESP-IDF build).

An ESP-IDF build (fw-esp32) is linked otherwise than GNU ld links it, and its bundle says so: the component SOURCE is
in (main) is left out for the browser's objects, the linker scripts are rewritten where ld.lld reads them otherwise
(see esp_script), and the image's header and the bootloader, partition table and OTA data come along, for the
browser to make the program's image and its -full.bin as esptool and fw-esp32/tools/pack.py do.

Writes DIR/BOARD.pack.gz: one gzip of a 4-byte length, a JSON description and the files it names, all at paths of
their own (/sdk, /craftcore, /app, /build, /libc, /lib, /clang), never this machine's:
  - the headers SOURCE can include: every header under the include folders of its compile command, the C library's
    and clang's own;
  - what the link takes besides SOURCE's object: the startup files, every other object of the build and the libraries,
    without their debug sections, and the linker script;
  - the bootloader, to pack the result as fwimage.py does;
  - the compile and link commands, to run as they are given.
"""
import argparse
import gzip
import shutil
import json
import os
import re
import shlex
import struct
import subprocess
import sys

HEADERS = (".h", ".hpp", ".hh", ".inc", ".def")

p = argparse.ArgumentParser()
p.add_argument("build")
p.add_argument("--target", required=True)
p.add_argument("--source", default="main.c")
p.add_argument("--board", required=True)
p.add_argument("--webcc", required=True)
p.add_argument("--out", required=True)
a = p.parse_args()

B = os.path.realpath(a.build)
os.makedirs(a.out, exist_ok=True)
CRAFTCORE = os.path.realpath(os.path.join(os.path.dirname(__file__), "..", ".."))
cache = open(os.path.join(B, "CMakeCache.txt")).read()
# ESP-IDF's own description of the project, there for an ESP build only
desc_path = os.path.join(B, "project_description.json")
ESP = json.load(open(desc_path)) if os.path.exists(desc_path) else None
# The Pico SDK for a Pico; an STM32's headers and TinyUSB are fetched into the build (or FETCHCONTENT_BASE_DIR)
sdk = re.search(r"^PICO_SDK_PATH:\w+=(.*)$", cache, re.M)
SDK = os.path.realpath(sdk.group(1)) if sdk else None
deps = re.search(r"^FETCHCONTENT_BASE_DIR:\w+=(.*)$", cache, re.M)
DEPS = os.path.realpath(deps.group(1)) if deps else None
APP = os.path.realpath(re.search(r"^CMAKE_HOME_DIRECTORY:\w+=(.*)$", cache, re.M).group(1))
RESOURCE = os.path.realpath(os.path.join(a.webcc, "wasm-esp" if ESP else "wasm", "usr"))
IDF = os.path.realpath(ESP["idf_path"]) if ESP else None

cmds = subprocess.run(["ninja", "-C", B, "-t", "commands", a.target + ".elf"], capture_output=True, text=True,
                      check=True).stdout.splitlines()
source = os.path.realpath(os.path.join(APP, a.source))
compile_cmd = next(c for c in cmds if " -c " in c and c.split()[-1].endswith(a.source)
                   and os.path.realpath(os.path.join(B, c.split()[-1])) == source)
link_cmd = next(part for part in cmds[-1].split("&&") if a.target + ".elf" in part).strip()


def expand(args):
    """A command's @file arguments (ESP-IDF keeps its toolchain's flags and long link lines in them) in their place"""
    out = []
    for x in args:
        f = os.path.join(B, x[1:]) if x.startswith("@") else None
        out += expand(shlex.split(open(f).read())) if f and os.path.exists(f) else [x]
    return out


cc = expand(shlex.split(compile_cmd))
OBJCOPY = cc[0][:-3] + "objcopy" if cc[0].endswith("gcc") else os.path.join(os.path.dirname(cc[0]), "arm-none-eabi-objcopy")
# The C library's headers, wherever this gcc keeps them (Arm's own toolchain and a Linux distribution's differ): the
# folder of its search list that has stdio.h
probe = subprocess.run([cc[0], *[x for x in cc[1:] if x.startswith(("-m", "-f", "--specs")) and not x.startswith("-fmacro")], "-E", "-v", "-x", "c", os.devnull],
                       capture_output=True, text=True).stderr
search = probe.split("#include <...> search starts here:")[1].split("End of search list.")[0].split()
LIBC = next(os.path.realpath(d) for d in search if os.path.exists(os.path.join(d, "stdio.h")))
ROOTS = sorted([(B, "/build"), (CRAFTCORE, "/craftcore"), (APP, "/app"), (LIBC, "/libc/include"), (RESOURCE, "/clang")]
               + ([(SDK, "/sdk")] if SDK else []) + ([(DEPS, "/deps")] if DEPS else []) + ([(IDF, "/idf")] if IDF else []),
               key=lambda r: -len(r[0]))


def where(path, lib=False):
    """This machine's path -> the bundle's. The compiler's own startup files and libraries go to /lib by name."""
    path = os.path.realpath(path)
    for root, to in ROOTS:
        if path == root or path.startswith(root + os.sep):
            return to + path[len(root):].replace(os.sep, "/")
    if lib:
        return "/lib/" + os.path.basename(path)
    sys.exit(f"bundle: {path} is in none of the folders the bundle knows")


files = {}


def add(path, data=None):
    to = where(path)
    if to not in files:
        files[to] = open(path, "rb").read() if data is None else data
    return to


# Folders under an include folder that a device's own code does not include from: other boards' ports and examples
# of a library, its tests and tools, radio firmware blobs, C++'s library
SKIP_DIRS = {"CMakeFiles", "port", "ports", "example", "examples", "test", "tests", "tool", "tools", "doc", "docs",
             "firmware", "c++", "chipset", "3rd-party", "contrib", "programs", "visualstudio", "scripts"}
# clang's own headers for other processors than an Arm Cortex-M
OTHER_CPU = re.compile(r"intrin|avx|sse|mmx|amx|neon|sve|sme|mve|riscv|sifive|hexagon|htm|altivec|cuda|opencl|wasm|ppc|"
                       r"s390|lasx|lsx|vec|hlsl|cet|rtm|xop|fma|bmi|tbm|lzcnt|popcnt|tmmintrin|gfni|vaes|sha|kl|cldemote|"
                       r"serialize|tsx|wait|movdir|pconfig|sgx|ptwrite|rdseed|xsave|clflush|clwb|invpcid|enqcmd|hreset|"
                       r"uintr|prfchw|mwaitx|fxsr|cpuid|x86|ia32|immintrin|arm64|arm_bf16|arm_fp16|arm_vector")


def add_headers(folder, depth=4):
    if os.path.basename(folder.rstrip(os.sep)) in SKIP_DIRS:
        return
    root = folder.rstrip(os.sep).count(os.sep)
    for top, dirs, names in os.walk(folder):
        dirs[:] = [d for d in dirs if not d.startswith(".") and d not in SKIP_DIRS and top.count(os.sep) - root < depth]
        for n in names:
            if n.endswith(HEADERS):
                add(os.path.join(top, n))


def stripped(path, only=None):
    """The object or library without its debug sections; a library with only the members named in only, when given"""
    out = os.path.join(a.out, ".strip.tmp")
    if only:
        tmp = os.path.join(a.out, ".members.tmp")
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        AR = OBJCOPY[:-7] + "ar"
        subprocess.run([AR, "x", os.path.realpath(path), *only], cwd=tmp, check=True)
        subprocess.run([AR, "rcs", os.path.realpath(out) + ".a", *only], cwd=tmp, check=True)
        shutil.rmtree(tmp)
        path = out + ".a"
    subprocess.run([OBJCOPY, "--strip-debug", path, out], check=True)
    data = open(out, "rb").read()
    os.remove(out)
    if only:
        os.remove(path)
    return data


# ---- compile: the device's flags, clang's way of saying the rest
if ESP:
    # The RISC-V chips as their gcc is told (the C3 without atomics, the C6 with); the Xtensa ones by name, which
    # tells clang the windowed calls and the units ESP-IDF's libraries were built for. No -mlongcalls: clang's Xtensa
    # calls go through a register anyway. ESP-IDF's own choices: memcpy and memset not made inline, no jump tables.
    cpu = ESP["target"]
    if cpu in ("esp32", "esp32s3"):
        arch = [f"--target=xtensa", f"-mcpu={cpu}"]
    else:
        arch = ["--target=riscv32-esp-elf", next(x for x in cc if x.startswith("-march=")), next((x for x in cc if x.startswith("-mabi=")), "-mabi=ilp32")]
    cflags = [*arch, "-Os", "-ffunction-sections", "-fdata-sections", "-std=gnu17", "-resource-dir", "/clang",
              "-nostdlibinc", "-fno-temp-file", "-fno-builtin-memcpy", "-fno-builtin-memset", "-fno-jump-tables",
              "-Wno-unknown-attributes"]
else:
    cpu = next(x for x in cc if x.startswith("-mcpu=")).split("=")[1]
    triple = {"cortex-m0": "thumbv6m-none-eabi", "cortex-m0plus": "thumbv6m-none-eabi", "cortex-m4": "thumbv7em-none-eabi",
              "cortex-m33": "thumbv8m.main-none-eabi"}[cpu]
    # The float ABI and unit as the device's build has them: the RP2350's softfp, the nRF52's hard float
    fabi = next((x for x in cc if x.startswith("-mfloat-abi=")), "-mfloat-abi=softfp" if cpu == "cortex-m33" else "-mfloat-abi=soft")
    fpu = [x for x in cc if x.startswith("-mfpu=")] or (["-mfpu=fpv5-sp-d16"] if cpu == "cortex-m33" and fabi != "-mfloat-abi=soft" else [])
    cflags = [f"--target={triple}", f"-mcpu={cpu}", fabi, *fpu, "-Os", "-ffunction-sections", "-fdata-sections",
              "-std=gnu11", "-resource-dir", "/clang", "-nostdlibinc", "-fno-temp-file"]
defines = {}
it = iter(cc[1:])
for x in it:
    if x == "-isystem" or x == "-I":
        d = os.path.join(B, next(it))
        add_headers(d)
        cflags += [x, where(d)]
    elif x.startswith("-I"):
        add_headers(os.path.join(B, x[2:]))
        cflags.append("-I" + where(os.path.join(B, x[2:])))
    elif x.startswith("-D"):
        cflags.append(x)
        k, _, v = x[2:].partition("=")
        defines[k] = v
add_headers(LIBC)
cflags += ["-isystem", "/libc/include"]
for n in os.listdir(os.path.join(RESOURCE, "include")):
    if n.endswith(".h") and not OTHER_CPU.search(n):
        add(os.path.join(RESOURCE, "include", n))
# Generated headers name other files by this machine's paths (the board's header, for one): those files come along,
# and every such path in a header becomes the bundle's
INCLUDE_ABS = re.compile(rb'#\s*include\s+"(/[^"]+)"')
for path in list(files):
    for m in INCLUDE_ABS.finditer(files[path]):
        target = m.group(1).decode()
        if os.path.exists(target):
            add(target)
for path, data in files.items():
    if path.endswith(HEADERS):
        for root, to in ROOTS:
            data = data.replace(root.encode() + b"/", to.encode() + b"/")
        files[path] = data
files["/app/main.c"] = open(source, "rb").read()


def esp_script(text):
    """An ESP-IDF linker script as ld.lld reads it as GNU ld does.
    - In an output section, GNU ld takes `. = N` (and N made of SIZEOF, ALIGNOF and LENGTH) from the section's start;
      lld from address 0. Such an assignment is written from the section's start; one with a symbol or ORIGIN in it
      is an address already, and stays.
    - libstdc++'s destructors (.fini_array, .dtors) are dropped by GNU ld as unused; lld keeps them, and they would
      land in RTC memory. ESP-IDF never runs them: they are thrown away."""
    out, section, depth = [], None, 0
    for line in text.splitlines(keepends=True):
        m = re.match(r"\s*([.\w]+)\s*(\([^)]*\))?\s*:\s*(ALIGN\([^)]*\))?\s*(\{)?\s*$", line)
        if depth == 1 and m:
            section = m.group(1)
        if depth >= 2 and section:
            def relative(k):
                e = k.group(2)
                rest = re.sub(r"\b(SIZEOF|ALIGNOF|LENGTH)\s*\([^)]*\)", "0", e)
                rest = re.sub(r"0[xX][0-9a-fA-F]+|\d+[KM]?", "0", rest)
                if re.search(r"[A-Za-z_.]", rest):
                    return k.group(0)
                return f"{k.group(1)}. = ADDR({section}) + ({e.strip()});"
            line = re.sub(r"(^|[;{\s])\.\s*=\s*([^;=]+);", relative, line)
        depth += line.count("{") - line.count("}")
        if depth <= 1 and "}" in line:
            section = None
        out.append(line)
    return re.sub(r"(/DISCARD/\s*:\s*\{)", r"\1\n    *(.fini_array .fini_array.* .dtors .dtors.*)", "".join(out), count=1)


INCLUDE_LD = re.compile(r'^(\s*INCLUDE\s+)"?([^"\s]+)"?', re.M)


def linker_script(path, libdirs):
    """Adds a linker script and the scripts it INCLUDEs (looked for beside it, then in the link's -L folders, as ld
    does); each INCLUDE is rewritten to the bundle's path of what it found. The SDK's RP2350 scripts include the
    flash size the build generates."""
    def found(m):
        name = m.group(2)
        for d in [os.path.dirname(path), *[os.path.join(B, l) for l in libdirs]]:
            if os.path.exists(os.path.join(d, name)):
                return f'{m.group(1)}"{linker_script(os.path.join(d, name), libdirs)}"'
        sys.exit(f"bundle: {path} includes {name}, which is in none of its folders")
    text = INCLUDE_LD.sub(found, open(path).read())
    return add(path, (esp_script(text) if ESP else text).encode())


# ---- link: what gcc's driver hands its linker, for ld.lld
la = expand(shlex.split(link_cmd))
if ESP:
    # SOURCE is the whole of its component's archive (main): the browser's objects stand in its place
    own_obj = os.path.normpath(compile_cmd.split(" -o ")[1].split()[0])
    archive = next(c for c in cmds if re.search(r"-ar qc \S+\.a ", c) and own_obj in c.split())
    own = re.search(r"-ar qc (\S+\.a) ", archive).group(1)
    if len([x for x in next(c for c in archive.split("&&") if " qc " in c).split() if x.endswith((".o", ".obj"))]) != 1:
        sys.exit(f"bundle: {own} has more objects than {a.source}'s: the browser cannot stand in for it")
else:
    # by its whole name: lwIP's mdns_domain.c ends in main.c too
    own = next(x for x in la if x.endswith(("/" + a.source + ".o", "/" + a.source + ".obj")))
r = subprocess.run([x for x in la if x != "-fno-lto"] + ["-###"], cwd=B, capture_output=True, text=True)
line = next(l for l in r.stderr.splitlines() if "collect2" in l)
ca = shlex.split(line)[1:]
libdirs = [x[2:] for x in ca if x.startswith("-L")]
ldflags, objects_end = (["--no-check-sections"] if ESP else []), None   # ESP-IDF lays a C6's sections over each other on purpose
skip_next = False
for i, x in enumerate(ca):
    if skip_next:
        skip_next = False
        continue
    if x in ("-plugin", "-o", "-m", "-Map"):
        skip_next = True
        continue
    if x.startswith(("-plugin-opt", "-plugin=", "--sysroot", "-L", "-Map", "--Map", "--dynconfig", "-dynconfig")) or \
            x in ("-X", "--no-warn-rwx-segments", "-EL", "--cref", "-fno-lto", "--orphan-handling=warn"):
        continue
    if x in ("-lstdc++", "-lsupc++") and not ESP:
        continue                                          # the browser builds C: the link is the same without
    if x.startswith("-l"):
        name = "lib" + x[2:] + ".a"
        found = next((os.path.join(d, name) for d in libdirs if os.path.exists(os.path.join(d, name))), None)
        if not found:
            sys.exit(f"bundle: {x} is in none of {libdirs}")
        to = where(found, lib=True)
        # ESP-IDF's C++ (NVS) takes a few members of libstdc++ (7 MB): those GCC's link took. The browser's C asks
        # for none of the others.
        only = None
        if ESP and name in ("libstdc++.a", "libsupc++.a"):
            only = sorted(set(re.findall(re.escape(name) + r"\(([^)]+)\)", open(os.path.join(B, ESP["project_name"] + ".map")).read())))
        files.setdefault(to, stripped(found, only))
        ldflags.append(to)
        continue
    if x.startswith("--script=") or x.startswith("-T"):     # the Pico SDK's way, and -T (craftcore's for STM32)
        script = x.split("=", 1)[1] if x.startswith("--script=") else x[2:] or ca[i + 1]
        if x == "-T":
            skip_next = True
        # beside the build, or in a -L folder (ESP-IDF's)
        path = next((p for p in [os.path.join(B, script), *[os.path.join(B, d, script) for d in libdirs]] if os.path.exists(p)), None)
        if not path:
            sys.exit(f"bundle: the linker script {script} is in none of {libdirs}")
        ldflags.append("--script=" + linker_script(path, libdirs))
        continue
    if x.endswith((".o", ".obj")):
        path = os.path.join(B, x)
        if os.path.realpath(path) == os.path.realpath(os.path.join(B, own)):
            continue                                      # the browser's main.o, placed below
        to = where(path, lib=True)
        files.setdefault(to, stripped(path))
        ldflags.append(to)
        if not os.path.basename(x).startswith(("crtend", "crtn")):
            objects_end = len(ldflags)
        continue
    if x.endswith(".a"):
        path = os.path.join(B, x)
        if ESP and os.path.realpath(path) == os.path.realpath(os.path.join(B, own)):
            if "{main}" not in ldflags:
                ldflags.append("{main}")                  # the first time it is named; again in a group, not
            continue
        to = where(path, lib=True)
        files.setdefault(to, stripped(path))
        ldflags.append(to)
        continue
    ldflags.append(x)
# The browser's object goes last of the objects: a change in it then moves only what is linked after it, and the
# fewest flash sectors change.
if not ESP:
    ldflags.insert(objects_end, "{main}")

boot = os.path.join(B, "craft-boot.bin")
esp = None
if ESP:
    # What esptool's elf2image is told (flash mode, size and speed, the chip's revisions: the image header ESP-IDF's
    # build wrote) and where the image and the rest go in flash
    flasher = json.load(open(os.path.join(B, "flasher_args.json")))
    app = open(os.path.join(B, ESP["app_bin"]), "rb").read()
    sha_at = re.search(r"--elf-sha256-offset (0x[0-9a-fA-F]+)", open(os.path.join(B, "build.ninja")).read())
    esp = {"header": app[:24].hex(), "elfSha256At": int(sha_at.group(1), 16) if sha_at else 0,
           "app": int(flasher["app"]["offset"], 16),
           "flash": [[int(at, 16), add(os.path.join(B, f))] for at, f in sorted(flasher["flash_files"].items(), key=lambda x: int(x[0], 16))
                     if f != ESP["app_bin"]]}
meta = {
    "board": a.board, "target": a.target,
    "chip": ESP["target"] if ESP else "stm32" if "CRAFT_SYSMEM" in defines else "nrf52" if "CRAFT_APP" in defines
            else "stm32g0" if "fw-stm32g0" in defines.get("CRAFT_FW", "")
            else "stm32l4" if "fw-stm32l4" in defines.get("CRAFT_FW", "")
            else "stm32wba" if "fw-stm32wba" in defines.get("CRAFT_FW", "")
            else "stm32wl3" if "fw-stm32wl3" in defines.get("CRAFT_FW", "")
            else "stm32h5" if "fw-stm32h5" in defines.get("CRAFT_FW", "")
            else "sam" if "fw-sam" in defines.get("CRAFT_FW", "")
            else "efr32" if "CRAFT_CHIP_HEADER" in defines
            else "cc26x2" if "fw-cc26x2" in defines.get("CRAFT_FW", "")
            else "max32" if "fw-max32" in defines.get("CRAFT_FW", "")
            else "rp2350" if cpu == "cortex-m33" else "rp2040",
    "version": ESP["project_version"] if ESP else defines.get("CRAFT_VERSION", '"0.0.0"').strip('"\\'),
    "craftTarget": defines.get("CRAFT_TARGET", '""').strip('"\\') or a.board,
    "compiler": "esp" if ESP else "arm", "esp": esp,
    "bootVersion": re.search(r"^CRAFT_BOOT_VERSION:\w+=(.*)$", cache, re.M).group(1) if "CRAFT_BOOT_VERSION" in cache else None,
    "boot": add(boot) if os.path.exists(boot) else None,
    "source": "/app/main.c", "cflags": cflags, "ldflags": ldflags,
}

blob, index, seen = bytearray(), {}, {}
for path in sorted(files):
    data = files[path]
    if data not in seen:                                  # the same bytes twice (libg.a is libc.a) are kept once
        seen[data] = len(blob)
        blob += data
    index[path] = [seen[data], len(data)]
head = json.dumps({**meta, "files": index}, separators=(",", ":")).encode()
out = os.path.join(a.out, a.board + ".pack.gz")
with gzip.open(out, "wb", compresslevel=9) as f:
    f.write(struct.pack("<I", len(head)) + head + bytes(blob))
print(f"{out}: {len(files)} files, {len(blob) // 1024} kB, {os.path.getsize(out) // 1024} kB gzipped")
