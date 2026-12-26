## R_AARCH64_TLSLE_ADD_TPREL_LO12_NC takes the low 12 bits and is not checked
## for overflow. The HI12 relocation next to it holds the rest. The checked
## R_AARCH64_TLSLE_ADD_TPREL_LO12 still reports an overflow.

# RUN: %llvm-mc -filetype=obj -triple=aarch64 %s -o %t.o
# RUN: %link %linkopts -march aarch64 -static %t.o -o %t.out
# RUN: %objdump -d --no-show-raw-insn %t.out | %filecheck %s
# RUN: %llvm-mc -filetype=obj -triple=aarch64 --defsym CHECKED=1 %s -o %t.checked.o
# RUN: %not %link %linkopts -march aarch64 -static %t.checked.o -o %t.checked.out 2>&1 | %filecheck %s --check-prefix=ERR

## The TLS block starts 16 bytes after the thread pointer, so "far" is at
## 0x1010 and "farther" at 0x3018.
# CHECK:      <_start>:
# CHECK-NEXT: add x0, x0, #0x1, lsl #12
# CHECK-NEXT: add x0, x0, #0x10
# CHECK-NEXT: add x1, x1, #0x3, lsl #12
# CHECK-NEXT: add x1, x1, #0x18

# ERR-NOT: LO12_NC
# ERR: relocation R_AARCH64_TLSLE_ADD_TPREL_LO12 out of range: 4112 is not in {{\[0, 4095\]}}

.text
.globl _start
_start:
  add x0, x0, :tprel_hi12:far
  add x0, x0, :tprel_lo12_nc:far
  add x1, x1, :tprel_hi12:farther
  add x1, x1, :tprel_lo12_nc:farther
.ifdef CHECKED
  add x2, x2, :tprel_lo12:far
.endif

.section .tbss,"awT",@nobits
.balign 8
  .zero 4096
far:
  .zero 8200
farther:
  .zero 8
