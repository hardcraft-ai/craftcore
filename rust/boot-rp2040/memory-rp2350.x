/* SPDX-License-Identifier: Apache-2.0 */
/* The bootloader's 32 kB at the start of the flash (craftcore-boot's layout RP2350_4M), the version as text in the
   last 16 bytes. The boot ROM starts what has an image definition in the flash's first 4 kB: it comes right after the
   vector table. */
MEMORY
{
    FLASH   : ORIGIN = 0x10000000, LENGTH = 32K - 16
    VERSION : ORIGIN = 0x10007FF0, LENGTH = 16
    RAM     : ORIGIN = 0x20000000, LENGTH = 512K
}

SECTIONS
{
    .start_block : ALIGN(4)
    {
        __start_block_addr = .;
        KEEP(*(.start_block));
    } > FLASH
} INSERT AFTER .vector_table;

/* the program's code moves on by that much */
_stext = ADDR(.start_block) + SIZEOF(.start_block);

SECTIONS
{
    .boot_version :
    {
        KEEP(*(.boot_version));
    } > VERSION
}
