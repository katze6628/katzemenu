ENTRY(menu_entry)
PHDRS
{
  text PT_LOAD FLAGS(7);
  constants PT_LOAD FLAGS(6);
  data PT_LOAD FLAGS(6);
  dynamic PT_DYNAMIC FLAGS(4);
}
SECTIONS
{
  . = 0;
  .text : { *(.text .text.*) } :text
  . = ALIGN(16);
  .data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) *(.got .got.*) } :constants
  .rodata : { *(.rodata .rodata.*) } :constants
  . = ALIGN(0x4000);
  .dynamic : { *(.dynamic) } :constants :dynamic
  .dynsym : { *(.dynsym) } :constants
  .gnu.hash : { *(.gnu.hash) } :constants
  .hash : { *(.hash) } :constants
  .dynstr : { *(.dynstr) } :constants
  .rela.dyn : { *(.rela.dyn) } :constants
  . = ALIGN(0x4000);
  .data : { *(.data .data.*) } :data
  .bss : { *(.bss .bss.* COMMON) } :data
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
VERSION
{
  { global: memset; memcpy; local: *; };
}
