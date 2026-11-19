SECTIONS {
  .text : { *(.text*) }
  .frames : {
    *foo.o(.eh_frame)
    *terminator.o(.eh_frame)
  }
}
