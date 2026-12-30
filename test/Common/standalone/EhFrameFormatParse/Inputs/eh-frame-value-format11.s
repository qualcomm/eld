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
  .byte 4
  .byte 0

  .long 12
  .long 0x16
  .quad 0x234
