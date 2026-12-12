#!/bin/sh
# Builds anthropic.js, the Anthropic TypeScript SDK as one ES module for the browser, for console/chat.js.
# Usage: sh tools/chat/build.sh OUTDIR     (needs Node and npm; the versions are pinned in package-lock.json)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(mkdir -p "${1:-.}" && cd "${1:-.}" && pwd)
cd "$HERE"
npm ci --no-audit --no-fund --silent
npx esbuild entry.js --bundle --format=esm --minify --target=es2020 --legal-comments=eof --outfile="$OUT/anthropic.js"
