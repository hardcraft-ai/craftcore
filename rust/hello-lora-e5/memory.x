/* SPDX-License-Identifier: Apache-2.0 */
/* The program's place behind the update bootloader: slot A of craftcore-boot's layout STM32WL_256K, less its last
   page, which holds the manifest. */
MEMORY
{
    FLASH : ORIGIN = 0x08006800, LENGTH = 112K
    RAM   : ORIGIN = 0x20000000, LENGTH = 64K
}
