/* SPDX-License-Identifier: Apache-2.0 */
/* The STM32WL33CC of a NUCLEO-WL33CC1. The start of its RAM is the boot ROM's. */
MEMORY
{
    FLASH : ORIGIN = 0x10040000, LENGTH = 256K
    RAM   : ORIGIN = 0x20000100, LENGTH = 32K - 256
}
