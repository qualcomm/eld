## R_RISCV_SET_ULEB128 decides for the SET/SUB pair. If its symbol is discarded,
## the pair gets the tombstone of SET. If only the symbol of SUB is discarded,
## that symbol counts as 0 and the pair gets no tombstone.

# RUN: split-file %s %t
# RUN: %llvm-mc -filetype=obj %t/a.s -o %t.o
# RUN: %link %linkopts -e _start --gc-sections -T %t/a.t %t.o -o %t.out
# RUN: %readelf -x .debug_pairs %t.out | %filecheck %s
# RUN: %link %linkopts -e _start --gc-sections -T %t/a.t %t.o -o %t.42.out -z dead-reloc-in-nonalloc=.debug_pairs=0x42
# RUN: %readelf -x .debug_pairs %t.42.out | %filecheck %s --check-prefix=OVERRIDE

# CHECK:    0x00000000 80008000 a200b500
# OVERRIDE: 0x00000000 c200c200 a200b500

#--- a.s
.section .text.live,"ax",@progbits
.globl _start
_start:
  .space 16
live_end:
  .byte 0

.section .text.dead,"ax",@progbits
dead:
  .space 16
dead_end:
  .byte 0

.section .debug_pairs,"",@progbits
## Both are discarded.
.reloc ., R_RISCV_SET_ULEB128, dead_end+5
.reloc ., R_RISCV_SUB_ULEB128, dead+3
.byte 0x80, 0
## Only SET is discarded.
.reloc ., R_RISCV_SET_ULEB128, dead_end+5
.reloc ., R_RISCV_SUB_ULEB128, _start-32
.byte 0x80, 0
## Only SUB is discarded: 0x25 - 3.
.reloc ., R_RISCV_SET_ULEB128, live_end+5
.reloc ., R_RISCV_SUB_ULEB128, dead+3
.byte 0x80, 0
## Both are live: 0x25 - (0x10 - 32).
.reloc ., R_RISCV_SET_ULEB128, live_end+5
.reloc ., R_RISCV_SUB_ULEB128, _start-32
.byte 0x80, 0

#--- a.t
SECTIONS {
  .text 0x10 : { *(.text.live) *(.text.dead) }
  .debug_pairs 0 : { *(.debug_pairs) }
}
