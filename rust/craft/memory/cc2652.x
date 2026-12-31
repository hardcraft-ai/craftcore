/* SPDX-License-Identifier: Apache-2.0 */
/* The CC2652R1F of a LaunchPad. Its configuration has the flash's last 88 bytes. */
MEMORY
{
    FLASH : ORIGIN = 0x00000000, LENGTH = 352K - 88
    CCFG  : ORIGIN = 0x00057fa8, LENGTH = 88
    RAM   : ORIGIN = 0x20000000, LENGTH = 80K
}
SECTIONS
{
    .ccfg : { KEEP(*(.ccfg)) } > CCFG
}
ASSERT(SIZEOF(.ccfg) == 88, "the chip's configuration is 88 bytes")
