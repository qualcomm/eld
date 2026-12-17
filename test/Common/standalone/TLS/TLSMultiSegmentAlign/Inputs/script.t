PHDRS {
  CODE PT_LOAD;
  DATA_HI PT_LOAD;
  DATA_LO PT_LOAD;
  T_HI PT_TLS;
  T_LO PT_TLS;
}

SECTIONS {
  .text (0x10000) : { *(.text*) } :CODE
  .tdata.hi (0x48) : { *(.tdata.hi) } :DATA_HI :T_HI
  .tdata.lo (0x40) : { *(.tdata.lo) } :DATA_LO :T_LO
}
