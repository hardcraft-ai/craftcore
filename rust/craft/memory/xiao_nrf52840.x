/* SPDX-License-Identifier: Apache-2.0 */
/* An nRF52840 behind Adafruit's UF2 bootloader: the program from the end of the SoftDevice that the bootloader keeps
   (S140 7.x) up to the room for data, and the RAM that is a program's when that SoftDevice is on, as the C craftcore. */
MEMORY
{
    FLASH : ORIGIN = 0x00027000, LENGTH = 0xED000 - 0x27000
    RAM   : ORIGIN = 0x20006000, LENGTH = 0x20040000 - 0x20006000
}
