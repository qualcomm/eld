PHDRS {
  CODE PT_LOAD;
  DATA PT_LOAD;
  T PT_TLS;
}

SECTIONS {
  .text (0x10000) : { *(.text*) } :CODE
  .tdata.big  (0x14004) : { *(.tdata.big) }  :DATA :T
  .tdata.huge (0x14100) : { *(.tdata.huge) } :DATA :T
}
