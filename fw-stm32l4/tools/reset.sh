#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Starts the chip again through a J-Link: sh reset.sh PROBE core|pin
# (at another computer: CRAFT_HOST, see ../../fw-efr32/tools/jlink.mjs)
exec "${NODE:-node}" "$(dirname "$0")/../../fw-efr32/tools/jlink.mjs" "$1" reset "$2"
