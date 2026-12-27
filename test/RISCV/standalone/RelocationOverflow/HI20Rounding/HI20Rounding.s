## The low 12 bits are sign-extended, so HI20 is rounded by 0x800. On RV64 this
## makes 0x7ffff7ff the last address that lui+addi can reach, and
## 0xffffffff7ffff800 the first. R_RISCV_TPREL_HI20 has the same range.

# RUN: %llvm-mc -filetype=obj -triple=riscv64 %s -o %t.o
# RUN: %link -march riscv64 -static --defsym=sym=0x7ffff7ff %t.o -o %t.last
# RUN: %objdump -d --no-show-raw-insn %t.last | %filecheck %s --check-prefix=LAST
# RUN: %link -march riscv64 -static --defsym=sym=0xffffffff7ffff800 %t.o -o %t.first
# RUN: %objdump -d --no-show-raw-insn %t.first | %filecheck %s --check-prefix=FIRST
# RUN: %not %link -march riscv64 -static --defsym=sym=0x7ffff800 %t.o -o %t.above 2>&1 | %filecheck %s --check-prefix=ABOVE
# RUN: %not %link -march riscv64 -static --defsym=sym=0xffffffff7ffff7ff %t.o -o %t.below 2>&1 | %filecheck %s --check-prefix=BELOW

# RUN: %llvm-mc -filetype=obj -triple=riscv64 --defsym TLS=1 --defsym OFF=0x7ffff7ff %s -o %t.tls.o
# RUN: %link -march riscv64 -static %t.tls.o -o %t.tls
# RUN: %objdump -d --no-show-raw-insn %t.tls | %filecheck %s --check-prefix=TLS
# RUN: %llvm-mc -filetype=obj -triple=riscv64 --defsym TLS=1 --defsym OFF=0x7ffff800 %s -o %t.tlsabove.o
# RUN: %not %link -march riscv64 -static %t.tlsabove.o -o %t.tlsabove 2>&1 | %filecheck %s --check-prefix=TLSABOVE

## Addresses wrap on RV32, so everything is in range.
# RUN: %llvm-mc -filetype=obj -triple=riscv32 %s -o %t.32.o
# RUN: %link -march riscv32 -static --defsym=sym=0x7ffff800 %t.32.o -o %t.32
# RUN: %objdump -d --no-show-raw-insn %t.32 | %filecheck %s --check-prefix=FIRST

# LAST:      lui a0, 0x7ffff
# LAST-NEXT: addi a0, a0, 0x7ff
# FIRST:      lui a0, 0x80000
# FIRST-NEXT: addi a0, a0, -0x800
# ABOVE: relocation R_RISCV_HI20 out of range: 2147481600 is not in {{\[-2147485696, 2147481599\]}}
# BELOW: relocation R_RISCV_HI20 out of range: -2147485697 is not in {{\[-2147485696, 2147481599\]}}
# TLS:      lui a0, 0x7ffff
# TLS-NEXT: add a0, a0, tp
# TLS-NEXT: addi a0, a0, 0x7ff
# TLSABOVE: relocation R_RISCV_TPREL_HI20 out of range: 2147481600 is not in {{\[-2147485696, 2147481599\]}}

.globl _start
_start:
.ifdef TLS
  lui a0, %tprel_hi(v+OFF)
  add a0, a0, tp, %tprel_add(v+OFF)
  addi a0, a0, %tprel_lo(v+OFF)

.section .tbss,"awT",@nobits
v:
  .zero 8
.else
  lui a0, %hi(sym)
  addi a0, a0, %lo(sym)
.endif
