SECTIONS {
  . = SIZEOF_HEADERS;
  .got : { *(.got) }
  .data : { *(.data) }
}
