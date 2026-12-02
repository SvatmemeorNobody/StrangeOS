ENTRY(efi_start)

SECTIONS
{
  . = 0;
  ImageBase = .;
  .hash : { *(.hash) }
  .gnu.hash : { *(.gnu.hash) }

  . = ALIGN(4096);
  .text : {
    *(.text)
    *(.text.*)
    *(.gnu.linkonce.t.*)
    *(.plt)
  }

  . = ALIGN(4096);
  .sdata : {
    *(.got.plt) *(.got)
    *(.srodata*)
    *(.sdata*)
    *(.sbss*)
    *(.scommon*)
  }

  . = ALIGN(4096);
  .data : {
    *(.rodata*)
    *(.data)
    *(.data.*)
    *(.gnu.linkonce.d.*)
    *(.bss*)
    *(COMMON)
  }

  . = ALIGN(4096);
  .dynamic : { *(.dynamic) }

  . = ALIGN(4096);
  .rela : {
    *(.rela.data)
    *(.rela.data.*)
    *(.rela.got)
    *(.rela.stab)
    *(.rela.text) /* FIX: Captures relocations from assembly code */
  }

  . = ALIGN(4096);
  .dynsym : { *(.dynsym) }
  . = ALIGN(4096);
  .dynstr : { *(.dynstr) }
  . = ALIGN(4096);
  .reloc : { *(.reloc) }
}
