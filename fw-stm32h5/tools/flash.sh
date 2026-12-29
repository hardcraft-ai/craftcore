#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to an STM32H563 through an ST-LINK with OpenOCD (0.12 or later), checks it and starts it.
#
#   sh flash.sh build/hello.bin [PROBE]
#
# PROBE: the ST-LINK's serial number, when more than one is plugged in. OPENOCD: the OpenOCD to run.
set -e
file=$1
[ -f "$file" ] || { echo "flash.sh FILE.bin [PROBE]" >&2; exit 2; }
case $file in *.bin) ;; *) echo "flash.sh: a .bin, not $file" >&2; exit 2 ;; esac
case $file in /*) ;; *) file=$PWD/$file ;; esac
here=$(cd "$(dirname "$0")" && pwd)
pick="adapter speed 4000"
[ -n "$2" ] && pick="adapter serial $2; $pick"
# OpenOCD's releases have no target for the family: a plain Cortex-M behind access port 1, reset through the core.
# The ST-LINK's SWD is dapdirect_swd in OpenOCD 0.12.0 and swd in later ones
out=$(${OPENOCD:-openocd} -f interface/stlink-dap.cfg -c "$pick" \
    -c "if {[catch {transport select dapdirect_swd}]} {transport select swd}" \
    -c "swd newdap h5 cpu -enable; dap create h5.dap -chain-position h5.cpu" \
    -c "target create h5.cpu cortex_m -dap h5.dap -ap-num 1 -work-area-phys 0x20000000 -work-area-size 0x4000" \
    -c "cortex_m reset_config sysresetreq; init; reset halt" \
    -c "source $here/flash.tcl; h5_flash $file; h5_verify $file; reset run; shutdown" 2>&1) || true
echo "$out" | grep -E "h5:|Error" || echo "$out" | tail -5
# OpenOCD's exit status does not say whether the image was written: the check read back does
echo "$out" | grep -q "h5: verified" || { echo "flash.sh: not written" >&2; exit 1; }
