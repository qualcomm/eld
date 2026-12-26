## The offset of a TLS relocation that is resolved to a constant is S + A.
## Check it for local-exec, and for initial-exec and TLSDESC code that is
## converted to movz/movk in a static link.

# RUN: %llvm-mc -filetype=obj -triple=aarch64 %s -o %t.o
# RUN: %link %linkopts -march aarch64 -static %t.o -o %t.out
# RUN: %objdump -d --no-show-raw-insn %t.out | %filecheck %s

## The TLS block starts 16 bytes after the thread pointer, so "var" is at 0x10
## and "var + 0x12008" at 0x12018. "desc" is at 0x18: a symbol of its own, since
## TLSDESC gives it a GOT slot and initial-exec would load from that slot.
# CHECK:      <_start>:
# CHECK-NEXT: add x0, x0, #0x10
# CHECK-NEXT: add x0, x0, #0x18
# CHECK-NEXT: add x1, x1, #0x12, lsl #12
# CHECK-NEXT: add x1, x1, #0x18
# CHECK-NEXT: mov{{z?}} x2, #0x10000
# CHECK-NEXT: movk x2, #0x2018
# CHECK-NEXT: mov{{z?}} x0, #0x10000
# CHECK-NEXT: movk x0, #0x2018

.text
.globl _start
_start:
  add x0, x0, :tprel_lo12_nc:var
  add x0, x0, :tprel_lo12:var+8
  add x1, x1, :tprel_hi12:var+0x12008
  add x1, x1, :tprel_lo12_nc:var+8
  adrp x2, :gottprel:var+0x12008
  ldr x2, [x2, :gottprel_lo12:var+0x12008]
  adrp x0, :tlsdesc:desc+0x12000
  ldr x1, [x0, :tlsdesc_lo12:desc+0x12000]
  add x0, x0, :tlsdesc_lo12:desc+0x12000
  .tlsdesccall desc
  blr x1

.section .tbss,"awT",@nobits
.balign 8
.type var, @object
var:
  .zero 8
.type desc, @object
desc:
  .zero 0x13000
