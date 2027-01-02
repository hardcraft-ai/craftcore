#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Tests that need no board
set -e
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DCRAFT_STORE=1 -Icommon tests/store.c common/store.c -o "$OUT/store"
"$OUT/store"
for WHERE in 1 2; do            # the log of events: in RAM, in flash
    ${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DCRAFT_LOG=$WHERE -Icommon tests/log.c -o "$OUT/log$WHERE"
    "$OUT/log$WHERE"
done

# The line protocol: the C craftcore and the Rust one (rust/craftcore) answer the same bytes the same way
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DCRAFT_FW='"fw-test"' -DCRAFT_VERSION='"1.2.3"' \
    -Icommon tests/line_host.c common/line.c common/id.c -o "$OUT/line"
"$OUT/line" < tests/line.in > "$OUT/line.c.out"
# a build for a board says which: ++id and ++ver end with it
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DCRAFT_FW='"fw-test"' -DCRAFT_VERSION='"1.2.3"' -DCRAFT_TARGET='"tiny2040"' \
    -Icommon tests/line_host.c common/line.c common/id.c -o "$OUT/line-for"
printf '++id\n++ver\n' | "$OUT/line-for" > "$OUT/for.out"
test "$(grep -c 'fw-test 1.2.3 (tiny2040)$' "$OUT/for.out")" = 2 || { cat "$OUT/for.out"; exit 1; }
if command -v cargo >/dev/null; then
    (cd rust/craftcore && cargo test -q && cargo build -q --example host)
    "${CARGO_TARGET_DIR:-rust/craftcore/target}/debug/examples/host" < tests/line.in > "$OUT/line.rs.out"
    cmp "$OUT/line.c.out" "$OUT/line.rs.out"
    echo "line: C and Rust agree, $(wc -c < "$OUT/line.c.out" | tr -d ' ') bytes of replies"
    # Firmware update: images the whole way round on a flash in memory, with the bootloader's own code
    (cd rust/craftcore-boot && cargo test -q)
    (cd rust/craftcore-store && cargo test -q --features seal)
    (cd rust/fwpack && cargo build -q)
    echo "fw: update, trial and the way back on a flash in memory; settings through thousands of writes, sealed ones opened only where they were sealed"
else
    echo "line: no cargo here, the Rust craftcore was not compared"
fi

# The console's and the IDE's scripts parse
if command -v node >/dev/null; then
    node tests/scripts.mjs
    node tests/imx.mjs
else
    echo "scripts: no node here, the console's scripts were not checked"
fi

# the console's project layout and device identification
if command -v node >/dev/null 2>&1; then node tests/console.mjs; fi

# Firmware update by differences: the console's sender against the Pico's receiver, and the Rust one
if command -v node >/dev/null 2>&1; then
    ${CC:-cc} -std=gnu11 -Wall -Wextra -g -O1 -fsanitize=address,undefined -DCRAFT_BOOTLOADER=1 -DCRAFT_TARGET='"test"' -DCRAFT_VERSION='"1.0.0"' \
        -Itests/pico -Icommon -Ifw-pico/src -Ifw-pico/boot tests/fw_pico.c fw-pico/src/fw.c fw-pico/boot/sha256.c common/delta.c -o "$OUT/fw_pico"
    node tests/delta.mjs "$OUT/fw_pico"
    if command -v cargo >/dev/null; then        # and against the Rust craftcore's
        (cd rust/craftcore && cargo build -q --example fw_host)
        node tests/delta.mjs "${CARGO_TARGET_DIR:-rust/craftcore/target}/debug/examples/fw_host"
    fi
fi
