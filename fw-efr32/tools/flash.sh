#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to a Silicon Labs board through its own J-Link, checks it and starts it: see jlink.mjs, which needs the
# rest of this repository beside it.
#
#   sh flash.sh build/hello.bin PROBE        PROBE: the J-Link's serial number
exec "${NODE:-node}" "$(dirname "$0")/jlink.mjs" "$2" flash "$1"
