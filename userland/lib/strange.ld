ENTRY(_start)

SECTIONS {
    . = 0x40000000;

    .text : ALIGN(16) {
        *(.text.start)
        *(.text*)
        *(.rodata*)
        *(.data*)
    }

    .bss : ALIGN(4096) {
        *(.bss*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.rela*)
        *(.rel.*)
        *(.got*)
        *(.plt*)
    }
}
