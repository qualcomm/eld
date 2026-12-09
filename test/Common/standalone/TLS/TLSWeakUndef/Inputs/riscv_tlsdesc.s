.macro load dst, src
.ifdef ELF32
lw \dst, \src
.else
ld \dst, \src
.endif
.endm

  .text
  .globl foo_desc
  .weak w
foo_desc:
.Ltlsdesc_hi0:
  auipc a2, %tlsdesc_hi(w)
  load  a3, %tlsdesc_load_lo(.Ltlsdesc_hi0)(a2)
  addi  a0, a2, %tlsdesc_add_lo(.Ltlsdesc_hi0)
  jalr  t0, 0(a3), %tlsdesc_call(.Ltlsdesc_hi0)
  add   a0, a0, tp
  ret
