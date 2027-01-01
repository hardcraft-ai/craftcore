/* SPDX-License-Identifier: Apache-2.0 */
/* An STM32L432: the smaller one of two, and its two RAMs, which follow each other. */
MEMORY
{
    FLASH : ORIGIN = 0x08000000, LENGTH = 128K
    RAM   : ORIGIN = 0x20000000, LENGTH = 64K
}
