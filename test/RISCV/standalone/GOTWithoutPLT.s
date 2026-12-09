# REQUIRES: riscv32 || riscv64
## Unrelaxed GOT references must not allocate the PLT's reserved GOT slots.
# RUN: %llvm-mc -triple=riscv32 -defsym=XLEN=4 -filetype=obj %s -o %t.32.o
# RUN: %llvm-mc -triple=riscv64 -defsym=XLEN=8 -filetype=obj %s -o %t.64.o
# RUN: %link %linkopts -m elf32lriscv --no-relax %t.32.o -o %t.32.static
# RUN: %link %linkopts -m elf64lriscv --no-relax %t.64.o -o %t.64.static
# RUN: %link %linkopts -m elf32lriscv -shared %t.32.o -o %t.32.shared
# RUN: %link %linkopts -m elf64lriscv -shared %t.64.o -o %t.64.shared
# RUN: %readelf -S -s %t.32.static | %filecheck %s --check-prefixes=CHECK,SIZE32
# RUN: %readelf -S -s %t.64.static | %filecheck %s --check-prefixes=CHECK,SIZE64
# RUN: %readelf -S -s %t.32.shared | %filecheck %s --check-prefixes=CHECK,SIZE32
# RUN: %readelf -S -s %t.64.shared | %filecheck %s --check-prefixes=CHECK,SIZE64

# CHECK-NOT: .got.plt
# CHECK-NOT: .plt
# CHECK: .got PROGBITS [[ADDR:[0-9a-f]+]]
# SIZE32-SAME: {{[0-9a-f]+}} 000008
# SIZE64-SAME: {{[0-9a-f]+}} 000010
# CHECK-NOT: .got.plt
# CHECK-NOT: .plt
# CHECK: [[ADDR]] {{.*}} _GLOBAL_OFFSET_TABLE_
# CHECK-NOT: .got.plt
# CHECK-NOT: .plt

.text
.globl _start
_start:
.Lvalue:
  auipc a0, %got_pcrel_hi(value)
.if XLEN == 4
  lw a0, %pcrel_lo(.Lvalue)(a0)
.else
  ld a0, %pcrel_lo(.Lvalue)(a0)
.endif
  ret
.data
.globl value
value:
  .word 42
