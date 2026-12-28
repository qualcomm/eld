PHDRS {
  data PT_LOAD FLAGS(6);
  tls PT_TLS FLAGS(4);
}
SECTIONS {
  .tdata 0x10000 : { *(.tdata) } :data :tls
  .tbss 0x20000 (NOLOAD) : { *(.tbss) } :data :tls
}
