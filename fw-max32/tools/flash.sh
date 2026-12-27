#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to a MAX32657EVKIT through its own J-Link, checks it and starts it: see ../../fw-efr32/tools/jlink.mjs,
# which needs the rest of this repository beside it.
#
#   sh flash.sh build/hello.bin PROBE        PROBE: the J-Link's serial number
CRAFT_CHIPS=max32657 exec "${NODE:-node}" "$(dirname "$0")/../../fw-efr32/tools/jlink.mjs" "$2" flash "$1"
