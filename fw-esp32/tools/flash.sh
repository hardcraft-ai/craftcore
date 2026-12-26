#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Updates an ESP32 board that runs craftcore, over the serial port of its USB chip (++fw), and confirms the new program.
#
#   sh flash.sh build/hello.fw PROBE        PROBE: the USB chip's serial number
#
# For the first installation see README.md: esptool, or the console.
set -e
case $1 in *.fw) ;; *) echo "flash.sh: hello.fw, the program alone, not $1" >&2; exit 2 ;; esac
here=$(dirname "$0")
[ -f "$here/update.py" ] || here=$here/../../fw-pico/tools
port=$(python3 "$(dirname "$0")/port.py" "$2")
python3 "$here/update.py" "$port" "$1"
