.macro load dst, src
.ifdef ELF32
lw \dst, \src
.else
ld \dst, \src
.endif
.endm

  .text
  .globl foo
foo:
.Ltlsdesc_hi0:
  auipc a2, %tlsdesc_hi(big)
  load  a3, %tlsdesc_load_lo(.Ltlsdesc_hi0)(a2)
  addi  a0, a2, %tlsdesc_add_lo(.Ltlsdesc_hi0)
  jalr  t0, 0(a3), %tlsdesc_call(.Ltlsdesc_hi0)
  add   a0, a0, tp
  ret

  .globl foo_long
foo_long:
.Ltlsdesc_hi1:
  auipc a2, %tlsdesc_hi(huge)
  load  a3, %tlsdesc_load_lo(.Ltlsdesc_hi1)(a2)
  addi  a0, a2, %tlsdesc_add_lo(.Ltlsdesc_hi1)
  jalr  t0, 0(a3), %tlsdesc_call(.Ltlsdesc_hi1)
  add   a0, a0, tp
  ret

  .section .tdata.big,"awT",@progbits
  .p2align 6
  .globl big
big:
  .word 42

  .section .tdata.huge,"awT",@progbits
  .p2align 11
  .globl huge
huge:
  .word 99
