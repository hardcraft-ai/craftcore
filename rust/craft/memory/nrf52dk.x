/* SPDX-License-Identifier: Apache-2.0 */
/* The nRF52832 of Nordic's nRF52 DK: all its flash, and the lower half of its RAM, the only one that the early chips of
   the preview kit (PCA10036) can write. */
MEMORY
{
    FLASH : ORIGIN = 0x00000000, LENGTH = 512K
    RAM   : ORIGIN = 0x20000000, LENGTH = 32K
}
