PHDRS {
  CODE PT_LOAD;
  DATA PT_LOAD;
  T PT_TLS;
}

SECTIONS {
  .text (0x10000) : { *(.text*) } :CODE
  .tdata (0x14004) : { *(.tdata*) } :DATA :T
}
