## GOT references alone must not allocate the PLT's reserved GOT slots.
# RUN: %llvm-mc -triple=aarch64-none-elf -filetype=obj %s -o %t.o
# RUN: %link %linkopts --no-relax %t.o -o %t.static
# RUN: %link %linkopts -shared %t.o -o %t.shared
# RUN: %link %linkopts -static -pie %t.o -o %t.pie
# RUN: %readelf -S %t.static | %filecheck %s
# RUN: %readelf -S %t.shared | %filecheck %s
# RUN: %readelf -S %t.pie | %filecheck %s

# CHECK-NOT: .got.plt
# CHECK-NOT: .plt
# CHECK: .got PROGBITS {{[0-9a-f]+}} {{[0-9a-f]+}} 000008
# CHECK-NOT: .got.plt
# CHECK-NOT: .plt

.text
.globl _start
_start:
  adrp x0, :got:value
  ldr x0, [x0, :got_lo12:value]
  ret
.data
.globl value
value:
  .xword 42
