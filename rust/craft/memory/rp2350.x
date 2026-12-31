/* SPDX-License-Identifier: Apache-2.0 */
/* The program's place behind the update bootloader: slot A of craftcore-boot's layout RP2350_4M, less its last
   erase unit, which holds the manifest. */
MEMORY
{
    FLASH : ORIGIN = 0x10010000, LENGTH = 1024K - 4K
    RAM   : ORIGIN = 0x20000000, LENGTH = 512K
}
