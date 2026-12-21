#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to an STM32WL3 through an ST-LINK with OpenOCD (0.12 or later), checks it and starts it.
#
#   sh flash.sh build/hello.bin [PROBE]
#
# PROBE: the ST-LINK's serial number, when more than one is plugged in. OPENOCD: the OpenOCD to run.
set -e
file=$1
[ -f "$file" ] || { echo "flash.sh FILE.bin [PROBE]" >&2; exit 2; }
case $file in /*) ;; *) file=$PWD/$file ;; esac
here=$(cd "$(dirname "$0")" && pwd)
pick="adapter speed 1000"
[ -n "$2" ] && pick="adapter serial $2; $pick"
# OpenOCD has no target for the chip: a plain Cortex-M on the SWD port, reset through the core. The ST-LINK's
# SWD is dapdirect_swd in OpenOCD 0.12.0 and swd in later ones
out=$(${OPENOCD:-openocd} -f interface/stlink-dap.cfg -c "$pick" \
    -c "if {[catch {transport select dapdirect_swd}]} {transport select swd}" \
    -c "swd newdap wl3 cpu -enable; dap create wl3.dap -chain-position wl3.cpu" \
    -c "target create wl3.cpu cortex_m -dap wl3.dap -work-area-phys 0x20006000 -work-area-size 0x1000" \
    -c "cortex_m reset_config sysresetreq; init; reset halt" \
    -c "source $here/flash.tcl; wl3_flash $file; wl3_verify $file; reset run; shutdown" 2>&1) || true
echo "$out" | grep -E "wl3:|Error" || echo "$out" | tail -5
# OpenOCD's exit status does not say whether the image was written: the check read back does
echo "$out" | grep -q "wl3: verified" || { echo "flash.sh: not written" >&2; exit 1; }
