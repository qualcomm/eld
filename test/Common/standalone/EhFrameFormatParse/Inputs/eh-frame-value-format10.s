.text
.globl foo
foo:
  nop

.section .eh_frame, "a"
  .long 14
  .long 0
  .byte 1
  .asciz "zR"
  .byte 1
  .byte 1
  .byte 1
  .byte 1
  .byte 3
  .byte 0

  .long 8
  .long 0x16
  .long foo + 0x234
