SECTIONS {
  . = 0x10000;
  .text : { *(.text.aaa) *(.text*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) }
}
