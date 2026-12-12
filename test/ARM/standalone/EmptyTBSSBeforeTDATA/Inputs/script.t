PHDRS {
  data PT_LOAD FLAGS(6);
  tls PT_TLS FLAGS(4);
}
SECTIONS {
  .tbss 0x10000 (NOLOAD) : { *(.tbss) } :data :tls
  .tdata 0x20000 : { *(.tdata) } :data :tls
}
