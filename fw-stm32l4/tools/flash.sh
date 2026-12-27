#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to an STM32L4 through a J-Link on its debug port, checks it and starts it: see
# ../../fw-efr32/tools/jlink.mjs, which needs the rest of this repository beside it, and reaches a J-Link at another
# computer itself (CRAFT_HOST).
#
#   sh flash.sh build/hello.bin PROBE        PROBE: the J-Link's serial number
CRAFT_CHIPS=stm32l4 exec "${NODE:-node}" "$(dirname "$0")/../../fw-efr32/tools/jlink.mjs" "$2" flash "$1"
