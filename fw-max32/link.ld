/* SPDX-License-Identifier: Apache-2.0 */
/* craftcore for the MAX32657: the program from the start of flash, the vector table first; RAM for data, bss and the
   stack from its top. Both by their secure addresses: the chip starts in the secure state and the program stays in it. */
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x11000000, LENGTH = 1M
    RAM   (rwx) : ORIGIN = 0x30000000, LENGTH = 256K
}
ENTRY(Reset_Handler)
_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > FLASH
    .text : {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH
    .ARM.exidx : { *(.ARM.exidx* .gnu.linkonce.armexidx.*) } > FLASH
    .eh_frame : { KEEP(*(.eh_frame .eh_frame.*)) } > FLASH
    /* first in RAM, so that the next version of a program finds it where the last one had it */
    .noinit (NOLOAD) : { *(.noinit .noinit.*) . = ALIGN(4); } > RAM
    _sidata = LOADADDR(.data);
    .data : {
        _sdata = .;
        *(.data .data.*)
        *(.ramfunc .ramfunc.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH
    .bss (NOLOAD) : {
        _sbss = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
    end = _ebss;
    /* the stack takes what is left; at least 1 kB of it */
    ASSERT(_ebss + 1024 <= _estack, "RAM overflowed: less than 1 kB is left for the stack")
}
