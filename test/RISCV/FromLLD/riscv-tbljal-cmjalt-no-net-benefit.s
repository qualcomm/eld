## Do not create a call table when its cost exactly cancels the call savings.
## On RV32, 22 far calls save 6 bytes each, exactly paying for the 32-entry
## prefix plus one cm.jalt entry: (32 + 1) * 4 = 22 * 6 = 132 bytes.
#
# RUN: %llvm-mc -filetype=obj -mattr=+relax,+zcmt %s -o %t.o
# RUN: %link %linkopts --relax-tbljal --no-relax-c --defsym foo=0x800000 %t.o -o %t
# RUN: %readelf -S %t | %filecheck --check-prefix=SEC %s
# RUN: %objdump -d -M no-aliases --mattr=+zcmt --no-show-raw-insn %t | %filecheck --check-prefix=DISASM %s
#
# SEC-NOT: .riscv.jvt
# DISASM-NOT: cm.jalt

.text
.globl _start
_start:
  .rept 22
  call foo
  .endr
