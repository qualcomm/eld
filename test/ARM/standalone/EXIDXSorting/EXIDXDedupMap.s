# REQUIRES: arm
#
## Verify that the map file identifies deduplicated EXIDX entries and points
## each one at the output address of its surviving entry. Include positive
## and negative implicit PREL31 addends in the removed function references.
# RUN: %llvm-mc -filetype=obj -triple=armv7a-none-linux-gnueabi %s -o %t.o
# RUN: %link %linkopts -MapStyle txt %t.o -Map %t.map -o %t.out
# RUN: %filecheck %s --check-prefix=MAP < %t.map
#
# MAP: .ARM.exidx.text.foo
# MAP: #EXIDX{{.*}}n=1{{.*}}dedup=1
# MAP: #P[0]{{.*}}off=0x0{{.*}}addr=0x[[FOO_KEPT:[0-9a-f]+]]
# MAP: #D[0]{{.*}}off=0x8{{.*}}unwind=0x1{{.*}}sym=.text.foo{{.*}}add=0x4{{.*}}kept=0x[[FOO_KEPT]]{{$}}
# MAP: .ARM.exidx.text.negative
# MAP: #EXIDX{{.*}}n=1{{.*}}dedup=1
# MAP: #P[0]{{.*}}off=0x0{{.*}}addr=0x[[NEGATIVE_KEPT:[0-9a-f]+]]
# MAP: #D[0]{{.*}}off=0x8{{.*}}unwind=0x80b0b0b0{{.*}}sym=negative_end{{.*}}add=0xfffffffffffffffc{{.*}}kept=0x[[NEGATIVE_KEPT]]{{$}}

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

.section .text.negative, "ax", %progbits
.globl negative_first, negative_end
negative_first:
  bx lr
  bx lr
negative_end:

.section .ARM.exidx.text.negative, "ao", %0x70000001, .text.negative
.word 0
.reloc .-4, R_ARM_PREL31, negative_first
.word 0x80b0b0b0
.word 0xfffffffc
.reloc .-4, R_ARM_PREL31, negative_end
.word 0x80b0b0b0
