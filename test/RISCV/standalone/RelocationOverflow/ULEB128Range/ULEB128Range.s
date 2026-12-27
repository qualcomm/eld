## A ULEB128 field keeps its length, so the overflow error shows the range that
## fits in it: 7 bits for each byte.

# RUN: %llvm-mc -filetype=obj %s -o %t.o
# RUN: %link %linkopts -e _start %t.o -o %t.out
# RUN: %readelf -x .debug_len %t.out | %filecheck %s
# RUN: %llvm-mc -filetype=obj --defsym ONE=1 %s -o %t.one.o
# RUN: %not %link %linkopts -e _start %t.one.o -o %t.one.out 2>&1 | %filecheck %s --check-prefix=ONE
# RUN: %llvm-mc -filetype=obj --defsym TWO=1 %s -o %t.two.o
# RUN: %not %link %linkopts -e _start %t.two.o -o %t.two.out 2>&1 | %filecheck %s --check-prefix=TWO
# RUN: %llvm-mc -filetype=obj --defsym NEG=1 %s -o %t.neg.o
# RUN: %not %link %linkopts -e _start %t.neg.o -o %t.neg.out 2>&1 | %filecheck %s --check-prefix=NEG

# CHECK: 0x00000000 7fff7f
# ONE: relocation R_RISCV_SUB_ULEB128 out of range: 128 is not in {{\[0, 127\]}}
# TWO: relocation R_RISCV_SUB_ULEB128 out of range: 16384 is not in {{\[0, 16383\]}}
# NEG: relocation R_RISCV_SUB_ULEB128 out of range: -1 is not in {{\[0, 127\]}}

.globl _start
_start:
  .word 0

.section .debug_len,"",@progbits
.reloc ., R_RISCV_SET_ULEB128, _start+127
.reloc ., R_RISCV_SUB_ULEB128, _start
.byte 0
.reloc ., R_RISCV_SET_ULEB128, _start+16383
.reloc ., R_RISCV_SUB_ULEB128, _start
.byte 0x80, 0
.ifdef ONE
.reloc ., R_RISCV_SET_ULEB128, _start+128
.reloc ., R_RISCV_SUB_ULEB128, _start
.byte 0
.endif
.ifdef TWO
.reloc ., R_RISCV_SET_ULEB128, _start+16384
.reloc ., R_RISCV_SUB_ULEB128, _start
.byte 0x80, 0
.endif
.ifdef NEG
.reloc ., R_RISCV_SET_ULEB128, _start
.reloc ., R_RISCV_SUB_ULEB128, _start+1
.byte 0
.endif
