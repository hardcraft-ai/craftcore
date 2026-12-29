#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Starts the chip again by its reset pin, through the board's nEDBG (at the computer CRAFT_HOST): sh reset.sh PROBE pin
exec "${NODE:-node}" "$(dirname "$0")/nedbg.mjs" "$1" reset "$2"
