#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# rustc as one WebAssembly (WASI, one thread) program that compiles and links for Arm Cortex-M in the browser, and its
# native twin, the compiler of the same sources that makes the libraries it reads (bundle.py).
#   bash tools/webrustc/build.sh WORKDIR     (a folder with room: Rust's and LLVM's sources and builds, about 15 GB)
#   ESP=1 bash tools/webrustc/build.sh OTHER   the same for Espressif's chips instead, a compiler of its own so that Arm's
#                                       stays small: Xtensa (ESP32, S3) and RISC-V (C3, C6), from Espressif's Rust and LLVM
# Leaves in WORKDIR/out: rustc.wasm.gz, rustc-twin-HOST.tar.gz (twin/bin/rustc, and in twin/ the core library for the
# boards) and rustc-licenses.txt. Takes an hour or two; J=jobs, 4 by default.
#
# Official sources at fixed commits, with patches/ on top: what a compiler needs to run under WASI (from
# github.com/rad-rs/rust-wasi and rust-llvm-wasi, after bjorn3's and YoWASP's work), and ours: no threads, no loading of
# procedural macros, only the boards' targets, and libraries without their documentation (RUSTC_NO_DOCS).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1" && cd "$1"; WORK=$PWD; SRC=$WORK/rust; J=${J:-4}
WASI_VER=29
# Cortex-M0+; M4 and M7 with an FPU; M33 with an FPU
if [ -n "${ESP:-}" ]; then
  # Espressif's 1.100.0.0: rustc's nightly of 16 November 2026 with Xtensa, and the LLVM that it names
  RUST_URL=https://github.com/esp-rs/rust; RUST_REV=860c29730837cf4d09ed05567438603730388d2a; PATCH=rust-esp.patch
  LLVM_URL=https://github.com/MabezDev/llvm-project; LLVM_REV=55411b076f99b6f1f0715380373fba59c8cb0352
  BOARDS=""; TARGETS=RISCV; EXPERIMENTAL=Xtensa       # the boards' core library is bundle.py's to make
else
  RUST_URL=https://github.com/rust-lang/rust; RUST_REV=5fb8a16f5f8244f9fbfe696487a9da223168a6c7; PATCH=rust.patch
  LLVM_URL=https://github.com/rust-lang/llvm-project; LLVM_REV=0a5579eb649d3634a9c30ac873300cc2944fa070
  BOARDS="thumbv6m-none-eabi thumbv7em-none-eabihf thumbv8m.main-none-eabihf"; TARGETS=ARM; EXPERIMENTAL=
fi
case $(uname -sm) in
  "Darwin arm64") HOST=aarch64-apple-darwin; SDKH=arm64-macos; OWN=AArch64;;
  "Linux x86_64") HOST=x86_64-unknown-linux-gnu; SDKH=x86_64-linux; OWN=X86;;
  *) echo "host?"; exit 1;;
esac
SDK=$WORK/wasi-sdk-$WASI_VER.0-$SDKH
[ -d "$SDK" ] || curl -sfL https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-$WASI_VER/wasi-sdk-$WASI_VER.0-$SDKH.tar.gz | tar xzf -

get() { # dir url rev patch
  [ -f "$1/.patched" ] && return
  mkdir -p "$1"; [ -d "$1/.git" ] || git init -q "$1"
  git -C "$1" fetch -q --depth 1 "$2" "$3"; git -C "$1" checkout -q -f FETCH_HEAD
  git -C "$1" apply --whitespace=nowarn "$4"; touch "$1/.patched"
}
get "$SRC" "$RUST_URL" "$RUST_REV" "$HERE/patches/$PATCH"
get "$SRC/src/llvm-project" "$LLVM_URL" "$LLVM_REV" "$HERE/patches/llvm.patch"
git -C "$SRC" submodule update -q --init --depth 1 library/backtrace

# The wasm rustc takes its list of LLVM's libraries from the native llvm-config, so both LLVMs are built here from one
# source. The native one makes code for this machine, for the boards and for WebAssembly
cat > "$SRC/bootstrap.toml" <<END
profile = "compiler"
change-id = "ignore"
[rust]
codegen-backends = ["llvm"]
deny-warnings = false
llvm-bitcode-linker = false
debug = false
debug-assertions = false
debuginfo-level = 0
llvm-tools = false
strip = true
[llvm]
static-libstdcpp = true
download-ci-llvm = false
link-shared = false
targets = "$OWN;$TARGETS;WebAssembly"
ninja = true
experimental-targets = "$EXPERIMENTAL"
[build]
build = "$HOST"
host = ["wasm32-wasip1"]
target = [$([ -z "$BOARDS" ] || printf '"%s", ' $BOARDS)]
docs = false
extended = false
tools = []
submodules = false
cargo-native-static = true
[target.wasm32-wasip1]
wasi-root = "$SDK/share/wasi-sysroot"
linker = "$SDK/bin/clang"
codegen-backends = ["llvm"]
# rustc runs on the main thread, whose stack is what the linker gives it
rustflags = ["-Clink-arg=-lwasi-emulated-mman", "-Clink-arg=-Wl,-z,stack-size=33554432", "-Clink-arg=-Wl,--stack-first", "-Clink-arg=-Wl,--max-memory=4294967296"]
END
# asked for, though the boards' core library has no C in it
for t in $BOARDS; do cat >> "$SRC/bootstrap.toml" <<END
[target."$t"]
cc = "$SDK/bin/clang"
cxx = "$SDK/bin/clang++"
ar = "$SDK/bin/llvm-ar"
ranlib = "$SDK/bin/llvm-ranlib"
END
done

export WASI_SDK_PATH=$SDK WASI_SYSROOT=$SDK/share/wasi-sysroot CARGO_HOME=$WORK/cargo RUSTC_NO_DOCS=1
unset CARGO_TARGET_DIR RUSTFLAGS
# on macOS rustc strips with rust-objcopy, which is one of the llvm-tools left out above
mkdir -p bin; ln -sf "$SRC/build/$HOST/llvm/build/bin/llvm-objcopy" bin/rust-objcopy; export PATH=$WORK/bin:$PATH
ulimit -s "$(ulimit -Hs)"
B=$SRC/build/$HOST
rm -rf out && mkdir out
# No install: that wants cargo's sources too. First the browser's compiler, then by its twin (stage 1) the core library
# for the boards, and std for this machine: the libraries' macros and build scripts run here
(cd "$SRC" && ./x.py build -j"$J" --config bootstrap.toml --stage 2 compiler/rustc)
gzip -9 -c "$B/stage2-rustc/wasm32-wasip1/release/rustc-main.wasm" > out/rustc.wasm.gz
(cd "$SRC" && ./x.py build -j"$J" --config bootstrap.toml --stage 1 library --target "$HOST${BOARDS:+,${BOARDS// /,}}")
rm -rf twin && mkdir -p twin/lib/rustlib && cp -RL "$B/stage1/bin" twin/
cp -L "$B"/stage1/lib/librustc_driver* twin/lib/
for t in $HOST $BOARDS; do cp -RL "$B/stage1/lib/rustlib/$t" twin/lib/rustlib/; done
twin/bin/rustc --version
tar czf "out/rustc-twin-$HOST.tar.gz" twin

# The licences of what is in the compiler: Rust's, LLVM's, wasi-libc's and those of every crate its build fetched
{
  echo "rustc.wasm: the Rust compiler with LLVM and LLD in it, built from ${RUST_URL#https://} $RUST_REV"
  echo "and ${LLVM_URL#https://} $LLVM_REV with the patches of tools/webrustc, and their licences"
  one() { printf '\n%s\n%s\n\n' "==================== $1" "$(cat "$2")"; }
  for f in COPYRIGHT LICENSE-MIT LICENSE-APACHE; do one "Rust: $f" "$SRC/$f"; done
  one "LLVM" "$SRC/src/llvm-project/llvm/LICENSE.TXT"; one "LLD" "$SRC/src/llvm-project/lld/LICENSE.TXT"
  # each text once, under the names of all that have it
  find "$CARGO_HOME"/registry/src -mindepth 3 -maxdepth 3 -type f \( -iname 'licen[cs]e*' -o -iname 'copying*' -o -iname 'copyright*' -o -iname 'notice*' -o -iname 'unlicense*' \) | sort | python3 -c '
import sys, os
texts = {}
for p in sys.stdin.read().split("\n"):
    if p: texts.setdefault(open(p, errors="replace").read().strip(), []).append(os.path.basename(os.path.dirname(p)))
for t, n in texts.items(): print("\n==================== " + ", ".join(dict.fromkeys(n)) + "\n\n" + t)'
} > out/rustc-licenses.txt
ls -l out
