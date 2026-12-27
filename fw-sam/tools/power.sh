#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Cuts the chip's supply through the board's nEDBG (at the computer CRAFT_HOST): sh power.sh PROBE MILLISECONDS
exec "${NODE:-node}" "$(dirname "$0")/nedbg.mjs" "$1" power "$2"
