## Symbols in bytes deleted by ILUT must retain their original entry point.
#
# REQUIRES: riscv32
#
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi %s -o %t.o
# RUN: %link %linkopts %t.o --relax-ilut --image-base 0x08048000 \
# RUN:   -e _start -o %t
# RUN: %objdump -d --section=.text -M no-aliases \
# RUN:   --mattr=+experimental-xqccmi --no-show-raw-insn %t \
# RUN:   | %filecheck --check-prefix=DISASM %s
# RUN: %readelf -s %t | %filecheck --check-prefix=SYMS %s
# RUN: %readelf -x .data %t | %filecheck --check-prefix=DATA %s
#
# The first repeated pair has a symbol at its second instruction, and .data
# contains a relocation to that symbol. Keep that occurrence in line while
# folding the remaining copies.
#
# DISASM: <_start>:
# DISASM-NEXT: addi a0, a0, 0x1
# DISASM: <second>:
# DISASM-NEXT: addi a1, a1, 0x2
# DISASM-NEXT: addi a2, a2, 0x1
# DISASM: qc.cm.ilut
# SYMS: 08048078 {{.*}} second
# DATA: Hex dump of section '.data':
# DATA-NEXT: 0x{{[0-9a-f]+}} 78800408

.option norvc
.text
.globl _start, second
_start:
  addi a0, a0, 1
second:
  addi a1, a1, 2
  addi a2, a2, 1
  addi a0, a0, 1
  addi a1, a1, 2
  addi a2, a2, 2
  addi a0, a0, 1
  addi a1, a1, 2
  addi a2, a2, 3
  addi a0, a0, 1
  addi a1, a1, 2
  addi a2, a2, 4
  addi a0, a0, 1
  addi a1, a1, 2
  addi a2, a2, 5
  ret

.data
.globl pointer
pointer:
  .word second
