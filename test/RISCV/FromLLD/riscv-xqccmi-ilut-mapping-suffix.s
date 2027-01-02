## Suffixed local mapping symbols inside instruction pairs must not prevent
## ILUT packing. Older assemblers use these names to distinguish repeated
## mapping symbols. Ordinary symbols still protect interior instructions.
#
# REQUIRES: riscv32
#
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi %s -o %t.o
# RUN: %link %linkopts %t.o --relax-ilut=xqccmi -e _start -o %t
# RUN: %readelf -s %t.o | %filecheck --check-prefix=INPUT %s
# RUN: %readelf -x .text %t | %filecheck --check-prefix=TEXT %s
# RUN: %readelf -x .riscv.ilut %t | %filecheck --check-prefix=ILUT %s
#
# INPUT-DAG: NOTYPE LOCAL DEFAULT {{.*}} $a.1
# INPUT-DAG: NOTYPE LOCAL DEFAULT {{.*}} $d.1
# INPUT-DAG: NOTYPE LOCAL DEFAULT {{.*}} $t.1
# INPUT-DAG: NOTYPE LOCAL DEFAULT {{.*}} $x.1
# INPUT-DAG: NOTYPE LOCAL DEFAULT {{.*}} $x.2
#
## Each eight-byte pair becomes one two-byte qc.cm.ilut, followed by ret.
# TEXT: 0x{{[0-9a-f]+}} 00200020 00200020 00206780 0000
# ILUT: 0x{{[0-9a-f]+}} 13051500 93852500

.text
.option norvc
.globl _start
.local $a.1, $d.1, $t.1, $x.1, $x.2
_start:
  addi a0, a0, 1
$a.1:
  addi a1, a1, 2
  addi a0, a0, 1
$d.1:
  addi a1, a1, 2
  addi a0, a0, 1
$t.1:
  addi a1, a1, 2
  addi a0, a0, 1
$x.1:
  addi a1, a1, 2
  addi a0, a0, 1
$x.2:
  addi a1, a1, 2
  ret
