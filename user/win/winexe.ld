/* Linker script for winexe. Like user.ld, plus an executable window at the usual PE preferred
 * base for the loaded image (the kernel gives executable pages only to ELF segments), and the
 * table of functions we export to Windows programs. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
    pewin PT_LOAD FLAGS(7);
    top PT_LOAD FLAGS(6);
}

SECTIONS {
    . = 0x400000;
    .text : { *(.text.start) *(.text .text.*) } :text

    .rodata ALIGN(0x1000) : {
        *(.rodata .rodata.*)
        . = ALIGN(8);
        __winexports_start = .;
        KEEP(*(winexports))
        __winexports_end = .;
        BYTE(0)
    } :rodata
    .data ALIGN(0x1000) : { *(.data .data.*) BYTE(0) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data

    /* The window sits 5 GB away from the code, so the program's own data stays below it. The
     * kernel maps the highest segment's zero tail lazily and without execute rights, hence a
     * one-byte segment above the window. */
    . = 0x140000000;
    .pewin : { KEEP(*(.pewin)) } :pewin
    .pewin_top ALIGN(0x1000) : { KEEP(*(.pewin_top)) } :top

    /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}
