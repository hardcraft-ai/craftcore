#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to a Curiosity Nano through its own nEDBG, checks it and starts it: see nedbg.mjs, which needs the
# rest of this repository beside it, and reaches a board at another computer itself (CRAFT_HOST).
#
#   sh flash.sh build/hello.hex PROBE        PROBE: the nEDBG's serial number
exec "${NODE:-node}" "$(dirname "$0")/nedbg.mjs" "$2" flash "$1"
