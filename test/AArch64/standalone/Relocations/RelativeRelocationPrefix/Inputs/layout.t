SECTIONS {
  . = SIZEOF_HEADERS;
  .got 0x1000 : { *(.got) }
  .data 0x2000 : { *(.data) }
}
