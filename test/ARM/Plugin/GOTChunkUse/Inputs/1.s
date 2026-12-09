  .text
  .globl _start
_start:
  .word target(GOT_PREL)

  .globl target
  .set target, 0x40
