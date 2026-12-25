## ILUT entries are copied instructions, so mark their output section as code.
#
# REQUIRES: riscv32
#
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi %s -o %t.o
# RUN: %link %linkopts %t.o --relax-ilut --image-base 0x08048000 \
# RUN:   -e _start -o %t
# RUN: %readelf -S -s %t | %filecheck --check-prefix=SYMS %s
#
## Both symbols must belong to the ILUT output section. The source .text
## mapping symbol belongs to a different section.
# SYMS: [ 2] .riscv.ilut
# SYMS: {{.*}} NOTYPE LOCAL DEFAULT 2 $x
# SYMS: {{.*}} OBJECT GLOBAL HIDDEN 2 __ilut_base$

.option norvc
.text
.globl _start
_start:
  .rept 5
  addi a0, a0, 1
  .endr
  ret
