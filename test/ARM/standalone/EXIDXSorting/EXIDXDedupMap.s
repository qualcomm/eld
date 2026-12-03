# REQUIRES: arm
#
## Verify that the map file identifies deduplicated EXIDX entries and points
## each one at the output address of its surviving entry.
# RUN: %llvm-mc -filetype=obj -triple=armv7a-none-linux-gnueabi %s -o %t.o
# RUN: %link %linkopts -MapStyle txt %t.o -Map %t.map -o %t.out
# RUN: %filecheck %s --check-prefix=MAP < %t.map
#
# MAP: .ARM.exidx.text.foo
# MAP: #EXIDX{{.*}}n=1{{.*}}dedup=1
# MAP: #P[0]{{.*}}off=0x0
# MAP: #D[0]{{.*}}off=0x8{{.*}}unwind=0x1{{.*}}kept=0x{{[0-9a-f]+}}

.syntax unified

.section .text.foo, "ax", %progbits
.globl first
first:
  .fnstart
  bx lr
  .cantunwind
  .fnend

.globl second
second:
  .fnstart
  bx lr
  .cantunwind
  .fnend
