SECTIONS {
  . = 0x10000;
  .text : { *(.text*) }
  .foo : { *1.o(.eh_frame) }
}
