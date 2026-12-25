#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to an STM32G071 through an ST-LINK with OpenOCD, checks it and starts it.
#
#   sh flash.sh build/hello.bin [PROBE]        (or hello.elf)
#
# PROBE: the ST-LINK's serial number, when more than one is plugged in. OPENOCD: the OpenOCD to run.
set -e
file=$1
[ -f "$file" ] || { echo "flash.sh FILE.bin|FILE.elf [PROBE]" >&2; exit 2; }
case $file in /*) ;; *) file=$PWD/$file ;; esac
at=""
case $file in *.bin) at=0x08000000 ;; esac
pick="adapter speed 1800"
[ -n "$2" ] && pick="adapter serial $2; $pick"
# A chip that got its power with an empty flash goes to its ROM at every reset until bit 16 of FLASH_ACR is cleared
out=$(${OPENOCD:-openocd} -f interface/stlink.cfg -c "$pick" -f target/stm32g0x.cfg \
    -c "program $file $at verify" -c "mmw 0x40022000 0 0x10000; reset run; shutdown" 2>&1) || true
echo "$out" | grep -E "Verified|Error|wrote" || echo "$out" | tail -5
# The check read back says whether the program is there
echo "$out" | grep -q "Verified OK" || { echo "flash.sh: not written" >&2; exit 1; }
