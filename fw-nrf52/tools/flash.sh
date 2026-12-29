#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to Nordic's nRF52 DK or nRF5340 DK through its own J-Link, checks it and starts it: see
# ../../fw-efr32/tools/jlink.mjs, which needs the rest of this repository beside it. Only the pages the program needs are
# erased, never the whole chip: the UICR keeps the debug port open.
#
#   sh flash.sh build/hello.bin PROBE        PROBE: the J-Link's serial number
CRAFT_CHIPS="nrf52 nrf53" exec "${NODE:-node}" "$(dirname "$0")/../../fw-efr32/tools/jlink.mjs" "$2" flash "$1"
