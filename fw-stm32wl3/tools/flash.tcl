# SPDX-License-Identifier: Apache-2.0
# Writes a binary into the STM32WL3's main flash (0x10040000) through the flash's command registers, for OpenOCD:
# the chip has no flash driver there. See NOTES.md, "For probe tools".
set WL3_FLASH 0x40001000

proc wl3_wait {} {
    global WL3_FLASH
    for {set i 0} {$i < 100000} {incr i} {
        set r [read_memory [expr {$WL3_FLASH + 0x10}] 32 1]
        if {$r & 1} {
            mww [expr {$WL3_FLASH + 0x10}] 0x1f
            if {$r & 0xc} { error "wl3: flash error [format 0x%x $r]" }
            return
        }
    }
    error "wl3: the flash did not finish a command"
}

# The file goes into RAM first (at 0x20000100, behind what the ROM uses), padded with erased words to a whole
# 16 bytes, and from there 16 bytes at a time into the erased pages; rows that are all erased are skipped.
proc wl3_flash {file} {
    global WL3_FLASH
    set n [file size $file]
    set ram 0x20000100
    load_image $file $ram bin
    for {set i [expr {$n & ~3}]} {$i < $n + 16} {incr i 4} {
        if {$i >= $n} { mww [expr {$ram + $i}] 0xffffffff }
    }
    mww [expr {$WL3_FLASH + 0x10}] 0x1f
    for {set p 0} {$p < $n} {incr p 2048} {
        mww [expr {$WL3_FLASH + 0x18}] [expr {$p >> 2}]
        mww $WL3_FLASH 0x11
        wl3_wait
    }
    for {set o 0} {$o < $n} {incr o 16} {
        set w [read_memory [expr {$ram + $o}] 32 4]
        if {[lsearch -exact -not $w 4294967295] < 0} continue
        write_memory [expr {$WL3_FLASH + 0x40}] 32 $w
        mww [expr {$WL3_FLASH + 0x18}] [expr {$o >> 2}]
        mww $WL3_FLASH 0xcc
        wl3_wait
    }
    echo "wl3: wrote $n bytes"
}

# Reads the flash back against the file: one line that says whether they are the same, in every OpenOCD version
proc wl3_verify {file} {
    if {[catch {verify_image $file 0x10040000 bin} e]} {
        echo "wl3: not the same as the file: $e"
    } else {
        echo "wl3: verified [file size $file] bytes"
    }
}
