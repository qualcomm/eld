PHDRS {
  headers PT_PHDR PHDRS;
  text PT_LOAD FILEHDR PHDRS;
}

SECTIONS {
  . = 0xffffffff80001000;
  .text : { *(.text*) } :text
  .data : { *(.data*) } :text
  /DISCARD/ : { *(.ARM.exidx*) *(.eh_frame*) }
}
