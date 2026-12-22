#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to an STM32WBA through an ST-LINK with OpenOCD, checks it and starts it.
#
#   sh flash.sh build/hello.elf [PROBE]        (or hello.bin, written at the flash's start)
#
# PROBE: the ST-LINK's serial number, when more than one is plugged in. OPENOCD: the OpenOCD to run. It must know
# the family (target/stm32wbax.cfg, in xPack OpenOCD 0.12.0-7 and later); without OPENOCD the first one found that
# does is taken: on the PATH, then xPack's usual places.
set -e
file=$1
[ -f "$file" ] || { echo "flash.sh FILE.elf|FILE.bin [PROBE]" >&2; exit 2; }
case $file in /*) ;; *) file=$PWD/$file ;; esac
knows() { "$1" -c "find target/stm32wbax.cfg; shutdown" >/dev/null 2>&1; }
if [ -z "$OPENOCD" ]; then
    for o in $(command -v openocd) $HOME/opt/xpack-openocd-*/bin/openocd \
             $HOME/.local/xPacks/@xpack-dev-tools/openocd/*/.content/bin/openocd; do
        [ -x "$o" ] && knows "$o" && { OPENOCD=$o; break; }
    done
    [ -n "$OPENOCD" ] || { echo "flash.sh: no OpenOCD that knows the STM32WBA (xPack 0.12.0-7 or later)" >&2; exit 1; }
fi
at=""
case $file in *.bin) at=0x08000000 ;; esac
pick="adapter speed 4000"
[ -n "$2" ] && pick="adapter serial $2; $pick"
out=$("$OPENOCD" -f interface/stlink.cfg -c "$pick" -f target/stm32wbax.cfg \
    -c "program $file $at verify reset exit" 2>&1) || true
echo "$out" | grep -E "Verified|Error|wrote" || echo "$out" | tail -5
# The check read back says whether the program is there
echo "$out" | grep -q "Verified OK" || { echo "flash.sh: not written" >&2; exit 1; }
