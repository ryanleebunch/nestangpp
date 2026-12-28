/*
 * linker control script for 'bare metal' executables.
 * Ensures that _start defined in start.S is put at address 0
 * Uses the first 1MB of RAM, the stack is at the end, see start.S. The FPGA copies up to 256 KB (code and .data) from flash.
 */
MEMORY
{
    RAM  (RWX): ORIGIN = 0, LENGTH = 1M - 16K
}
SECTIONS
{
    .text :
    {
        start.o (.text)
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata*)
        *(.srodata*)
        _end = .;           /* as expected by syscalls.c */
    } >RAM

    /* global and static variable with initial values */
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        *(.sdata)
        *(.sdata*)
        . = ALIGN(4);
        _edata = .;
    } >RAM

    /* global and static variables without initial values. initialized to 0 by start.S */
    .bss :
    {
        . = ALIGN(4);
        _sbss = .;         /* start of bss, used by startup code */
        *(.bss)
        *(.bss*)
        *(.sbss)
        *(.sbss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;         /* end of bss, used by startup code */
    } >RAM

    /* large buffers that start.S does not have to clear */
    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        *(.noinit*)
    } >RAM

    .heap :
    {
        . = ALIGN(4);
        _heap_start = .;    /* define a global symbol at heap start */
    } >RAM
}
