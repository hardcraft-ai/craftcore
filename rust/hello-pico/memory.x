/* SPDX-License-Identifier: Apache-2.0 */
/* A Raspberry Pi Pico: 2 MB of flash, its first 256 bytes the second stage of the boot ROM's start-up. */
MEMORY
{
    BOOT2 : ORIGIN = 0x10000000, LENGTH = 0x100
    FLASH : ORIGIN = 0x10000100, LENGTH = 2048K - 0x100
    RAM   : ORIGIN = 0x20000000, LENGTH = 264K
}
