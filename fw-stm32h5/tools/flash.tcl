# SPDX-License-Identifier: Apache-2.0
# Writes a binary at the start of the STM32H563's flash (0x08000000) through the flash's registers, for OpenOCD: its
# releases have no driver for the family. 8 kB sectors, 1 MB a bank, written 16 bytes at a time.
set H5_FLASH 0x40022000

proc h5_wait {} {
    global H5_FLASH
    for {set i 0} {$i < 100000} {incr i} {
        set r [read_memory [expr {$H5_FLASH + 0x20}] 32 1]
        if {!($r & 0xb)} {
            # bits 17 to 23: an error of the last operation
            if {$r & 0xfe0000} { error "h5: flash error [format 0x%x $r]" }
            return
        }
    }
    error "h5: the flash did not finish"
}

# The file goes into RAM first, padded with erased words to a whole 16 bytes, and from there into the erased sectors.
proc h5_flash {file} {
    global H5_FLASH
    set n [file size $file]
    set ram 0x20000000
    if {$n > 0x30000} { error "h5: more than the RAM this goes through takes (192 kB): $n bytes" }
    if {[read_memory [expr {$H5_FLASH + 0x50}] 32 1] & 0x80000000} { error "h5: the banks are swapped (SWAP_BANK)" }
    load_image $file $ram bin
    for {set i [expr {$n & ~3}]} {$i < $n + 16} {incr i 4} {
        if {$i >= $n} { mww [expr {$ram + $i}] 0xffffffff }
    }
    if {[read_memory [expr {$H5_FLASH + 0x28}] 32 1] & 1} {
        mww [expr {$H5_FLASH + 4}] 0x45670123
        mww [expr {$H5_FLASH + 4}] 0xcdef89ab
    }
    mww [expr {$H5_FLASH + 0x30}] 0xff0000
    for {set s 0} {$s * 8192 < $n} {incr s} {
        mww [expr {$H5_FLASH + 0x28}] [expr {$s << 6 | 4}]
        mww [expr {$H5_FLASH + 0x28}] [expr {$s << 6 | 0x24}]
        h5_wait
    }
    mww [expr {$H5_FLASH + 0x28}] 2
    for {set o 0} {$o < $n} {incr o 16} {
        write_memory [expr {0x08000000 + $o}] 32 [read_memory [expr {$ram + $o}] 32 4]
        h5_wait
    }
    mww [expr {$H5_FLASH + 0x28}] 1
    echo "h5: wrote $n bytes"
}

# Reads the flash back against the file: one line that says whether they are the same, in every OpenOCD version
proc h5_verify {file} {
    if {[catch {verify_image $file 0x08000000 bin} e]} {
        echo "h5: not the same as the file: $e"
    } else {
        echo "h5: verified [file size $file] bytes"
    }
}
