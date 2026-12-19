/* SPDX-License-Identifier: Apache-2.0 */
/* The bootloader's 32 kB at the start of the flash (craftcore-boot's layout RP2040_2M): the boot ROM's second stage
   in the first 256 bytes, and the version as text in the last 16. */
MEMORY
{
    BOOT2   : ORIGIN = 0x10000000, LENGTH = 0x100
    FLASH   : ORIGIN = 0x10000100, LENGTH = 32K - 0x100 - 16
    VERSION : ORIGIN = 0x10007FF0, LENGTH = 16
    RAM     : ORIGIN = 0x20000000, LENGTH = 264K
}

SECTIONS
{
    .boot_version :
    {
        KEEP(*(.boot_version));
    } > VERSION
}
