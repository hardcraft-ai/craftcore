#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Tests that need no board
set -e
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DCRAFT_STORE=1 -Icommon tests/store.c common/store.c -o "$OUT/store"
"$OUT/store"
# the console's project layout and device identification
if command -v node >/dev/null 2>&1; then node tests/console.mjs; fi
