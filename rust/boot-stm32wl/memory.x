/* SPDX-License-Identifier: Apache-2.0 */
/* The bootloader's 16 kB at the start of the flash (craftcore-boot's layout STM32WL_256K), its last 16 bytes
   the version as text. */
MEMORY
{
    FLASH   : ORIGIN = 0x08000000, LENGTH = 16K - 16
    VERSION : ORIGIN = 0x08003FF0, LENGTH = 16
    RAM     : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    .boot_version :
    {
        KEEP(*(.boot_version));
    } > VERSION
}
