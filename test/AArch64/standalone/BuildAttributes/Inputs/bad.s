  .text
  .globl j
j:
  ret

  .section .ARM.attributes, "", %0x70000003
  .byte 0x42       // The first byte must be 0x41, so this is damaged.
