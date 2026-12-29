#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Pulls the chip's reset (EN) low through the USB chip's lines, as the board's button does: sh reset.sh PROBE pin
[ "$2" = pin ] || { echo "reset.sh: only the pin, there is no debugger here" >&2; exit 2; }
exec python3 "$(dirname "$0")/port.py" "$1" reset
