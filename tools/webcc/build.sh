#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Clang, LLD and objcopy for ARM Cortex-M, built as one WebAssembly (WASI) program, so that the console compiles and
# links firmware in the browser.
#   sh tools/webcc/build.sh WORKDIR     (a folder with room: LLVM's sources and two builds, about 6 GB)
# Leaves WORKDIR/wasm/bin/llvm (the program: clang, ld.lld and llvm-objcopy by the name it is run as) and
# WORKDIR/wasm/usr/include (clang's own headers). Takes an hour or more; J=jobs, 4 by default.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:-.}" && cd "${1:-.}"
LLVM_REPO=https://github.com/YoWASP/llvm-project      # LLVM with the changes it needs to run under WASI
LLVM_REV=97196c8eeb1d495fa43bb8af2fb26af5ef5b89fb
WASI_VER=29
case $(uname -sm) in "Darwin arm64") HOST=arm64-macos;; "Linux x86_64") HOST=x86_64-linux;; *) echo "host?"; exit 1;; esac
SDK=wasi-sdk-$WASI_VER.0-$HOST
[ -d $SDK ] || curl -sL https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-$WASI_VER/$SDK.tar.gz | tar xzf -
SDKP=$(pwd)/$SDK
if [ ! -d llvm-src/.git ]; then
  git init -q llvm-src && git -C llvm-src remote add origin $LLVM_REPO
  git -C llvm-src fetch -q --depth 1 origin $LLVM_REV && git -C llvm-src checkout -q FETCH_HEAD
  # our fixes on top: see the patches
  for p in "$HERE"/patches/*.patch; do git -C llvm-src apply "$p"; done
fi
J=${J:-4}       # a few jobs only, at low priority: the machine runs other services
renice -n 20 $$ >/dev/null

# 1. The table generators, for this machine
if [ ! -x tblgen/bin/clang-tblgen ]; then
  cmake -G Ninja -B tblgen -S llvm-src/llvm -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD=ARM \
    -DLLVM_ENABLE_PROJECTS=clang -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF >/dev/null
  ninja -C tblgen -j$J llvm-tblgen clang-tblgen
fi

# 2. clang + lld + objcopy as one "llvm" program for wasm32-wasip1, ARM the only target
cat > wasi.cmake <<END
set(CMAKE_SYSTEM_NAME WASI)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_C_COMPILER $SDKP/bin/clang)
set(CMAKE_CXX_COMPILER $SDKP/bin/clang++)
set(CMAKE_C_COMPILER_TARGET wasm32-wasip1)
set(CMAKE_CXX_COMPILER_TARGET wasm32-wasip1)
set(CMAKE_AR $SDKP/bin/ar)
set(CMAKE_RANLIB $SDKP/bin/ranlib)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_C_FLAGS "--sysroot $SDKP/share/wasi-sysroot -D_WASI_EMULATED_MMAN -flto")
set(CMAKE_CXX_FLAGS "--sysroot $SDKP/share/wasi-sysroot -D_WASI_EMULATED_MMAN -flto")
set(CMAKE_EXE_LINKER_FLAGS "--sysroot $SDKP/share/wasi-sysroot -lwasi-emulated-mman -flto -Wl,--strip-all -Wl,--max-memory=4294967296 -Wl,-z,stack-size=8388608,--stack-first")
END
OFF=""
for t in LLVM_AR LLVM_AS LLVM_BCANALYZER LLVM_CAT LLVM_CFI_VERIFY LLVM_CONFIG LLVM_COV LLVM_CVTRES LLVM_CXXDUMP LLVM_CXXFILT LLVM_CXXMAP \
         LLVM_DIFF LLVM_DIS LLVM_DWARFDUMP LLVM_DWARFUTIL LLVM_DWP LLVM_EXEGESIS LLVM_EXTRACT LLVM_GSYMUTIL LLVM_IFS LLVM_JITLINK \
         LLVM_LIBTOOL_DARWIN LLVM_LINK LLVM_LIPO LLVM_LTO2 LLVM_LTO LLVM_MCA LLVM_MC LLVM_ML LLVM_MODEXTRACT LLVM_MT LLVM_NM \
         LLVM_OBJDUMP LLVM_PDBUTIL LLVM_PROFDATA LLVM_PROFGEN LLVM_RC LLVM_READOBJ LLVM_READTAPI LLVM_REDUCE LLVM_REMARKUTIL \
         LLVM_RTDYLD LLVM_SIM LLVM_SIZE LLVM_SPLIT LLVM_STRESS LLVM_STRINGS LLVM_SYMBOLIZER LLVM_TLI_CHECKER LLVM_UNDNAME LLVM_XRAY \
         LTO OBJ2YAML OPT REMARKS_SHLIB SANCOV SANSTATS YAML2OBJ BUGPOINT BUGPOINT_PASSES DSYMUTIL LLC LLI DSYMUTIL GOLD \
         LLVM_DEBUGINFOD LLVM_DEBUGINFOD_FIND LLVM_DEBUGINFO_ANALYZER LLVM_OPT_REPORT LLVM_ITANIUM_DEMANGLE_FUZZER LLVM_C_TEST \
         VFABI_DEMANGLE_FUZZER VERIFY_USELISTORDER LLVM_SHLIB REDUCE_CHUNK_LIST SPIRV_TOOLS XCODE_TOOLCHAIN OPT_VIEWER; do
  OFF="$OFF -DLLVM_TOOL_${t}_BUILD=OFF"
done
cmake -G Ninja -B wasm -S llvm-src/llvm -DCMAKE_TOOLCHAIN_FILE=$(pwd)/wasi.cmake -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DLLVM_NATIVE_TOOL_DIR=$(pwd)/tblgen/bin -DLLVM_TABLEGEN=$(pwd)/tblgen/bin/llvm-tblgen -DCLANG_TABLEGEN=$(pwd)/tblgen/bin/clang-tblgen \
  -DLLVM_TARGETS_TO_BUILD=ARM -DLLVM_DEFAULT_TARGET_TRIPLE=thumbv6m-none-eabi \
  -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TOOL_LLVM_DRIVER_BUILD=ON -DLLVM_TOOL_LLVM_OBJCOPY_BUILD=ON \
  -DLLVM_BUILD_STATIC=ON -DLLVM_ENABLE_PIC=OFF -DLLVM_ENABLE_THREADS=OFF -DLLVM_BUILD_SHARED_LIBS=OFF \
  -DLLVM_INCLUDE_UTILS=OFF -DLLVM_BUILD_UTILS=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
  -DLLVM_INCLUDE_DOCS=OFF -DLLVM_INCLUDE_RUNTIMES=OFF -DLLVM_BUILD_RUNTIME=OFF -DLLVM_BUILD_TOOLS=OFF $OFF \
  -DCLANG_ENABLE_ARCMT=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_BUILD_TOOLS=OFF \
  -DCLANG_BUILD_EXAMPLES=OFF -DCLANG_INCLUDE_DOCS=OFF -DCLANG_TOOL_CLANG_SCAN_DEPS_BUILD=OFF -DCLANG_TOOL_CLANG_INSTALLAPI_BUILD=OFF \
  -DCLANG_LINKS_TO_CREATE="clang" -DLLD_BUILD_TOOLS=OFF -DCLANG_RESOURCE_DIR=/usr >/dev/null
ninja -C wasm -j$J llvm-driver clang-resource-headers
ls -l wasm/bin/llvm*
