## GOT references alone must not allocate the PLT's reserved GOT slots.
# RUN: %llvm-mc -triple=armv7-none-eabi -filetype=obj %s -o %t.o
# RUN: %link %linkopts %t.o -o %t.static
# RUN: %link %linkopts -shared %t.o -o %t.shared
# RUN: %link %linkopts -static -pie %t.o -o %t.pie
# RUN: %readelf -S -s %t.static | %filecheck %s
# RUN: %readelf -S -s %t.shared | %filecheck %s
# RUN: %readelf -S -s %t.pie | %filecheck %s

# CHECK-NOT: .got.plt
# CHECK-NOT: .plt
# CHECK: .got PROGBITS [[ADDR:[0-9a-f]+]] {{[0-9a-f]+}} 000004
# CHECK-NOT: .got.plt
# CHECK-NOT: .plt
# CHECK: [[ADDR]] {{.*}} _GLOBAL_OFFSET_TABLE_
# CHECK-NOT: .got.plt
# CHECK-NOT: .plt

.syntax unified
.arm
.text
.globl _start
_start:
  .word value(GOT)
.data
.globl value
value:
  .word 42
