#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Fetch three.js for the 3D wiring viewer into DIR (default: vendor/ beside this script), checked by SHA-256 and cached
# in ~/.cache/hardcraft. three.js is MIT licensed (its LICENSE goes along); it is not kept in this repository.
#   sh vendor.sh [DIR]
set -eu
V=0.170.0
DIR=${1:-$(dirname "$0")/vendor}
C=${XDG_CACHE_HOME:-$HOME/.cache}/hardcraft/three-$V
mkdir -p "$C" "$DIR"
while read -r sum path; do
  f=$C/$(basename "$path")
  [ -f "$f" ] || curl -sfL -o "$f" "https://cdn.jsdelivr.net/npm/three@$V/$path"
  echo "$sum  $f" | shasum -a 256 -c --quiet - || { rm -f "$f"; echo "three.js $path: checksum differs" >&2; exit 1; }
  cp "$f" "$DIR/"
done <<'LIST'
08fd7545d13d2c7fb65ab691530a802dafefd638596501854f267d0fb13c39e7 build/three.module.min.js
80efaadea4f8a636a65fb0bd08bfef62f3d93a0bb94e2e7500f23176c5c07f4e examples/jsm/controls/OrbitControls.js
4c40a1ef62450b857c3b2aaf294936304cd552d965fbcd9d32d4c5bcf4ba4454 LICENSE
LIST
mv "$DIR/LICENSE" "$DIR/THREE-LICENSE"
