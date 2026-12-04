SECTIONS {
  . = 0x400000;
  .text : { *(.text*) }
  .vers : { *(.gnu.version) }
  .defs : { *(.gnu.version_d) }
}
