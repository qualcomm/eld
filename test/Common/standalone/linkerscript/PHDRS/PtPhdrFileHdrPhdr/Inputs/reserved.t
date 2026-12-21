PHDRS {
  headers PT_PHDR FILEHDR PHDRS;
  text PT_LOAD;
}

SECTIONS {
  . = 0x10000 + SIZEOF_HEADERS;
  .text : { *(.text*) } :text
  /DISCARD/ : { *(.ARM.exidx*) *(.eh_frame*) }
}
