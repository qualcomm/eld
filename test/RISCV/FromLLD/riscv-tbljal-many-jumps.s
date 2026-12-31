## Test table jump with many targets filling the cm.jt table (32 entries).
## Verify the .riscv.jvt section size accounts for all entries.
#
# RUN: %llvm-mc -filetype=obj -mattr=+relax,+zcmt \
# RUN:   -asm-macro-max-nesting-depth=33 %s -o %t.o
#
## Use --defsym for targets beyond c.j range so they can only be relaxed via
## table jump.
# RUN: %link %linkopts %t.o --relax-tbljal \
# RUN:   --defsym t0=0x100000 --defsym t1=0x100010 --defsym t2=0x100020 \
# RUN:   --defsym t3=0x100030 --defsym t4=0x100040 --defsym t5=0x100050 \
# RUN:   --defsym t6=0x100060 --defsym t7=0x100070 --defsym t8=0x100080 \
# RUN:   --defsym t9=0x100090 --defsym t10=0x1000a0 --defsym t11=0x1000b0 \
# RUN:   --defsym t12=0x1000c0 --defsym t13=0x1000d0 --defsym t14=0x1000e0 \
# RUN:   --defsym t15=0x1000f0 --defsym t16=0x100100 --defsym t17=0x100110 \
# RUN:   --defsym t18=0x100120 --defsym t19=0x100130 --defsym t20=0x100140 \
# RUN:   --defsym t21=0x100150 --defsym t22=0x100160 --defsym t23=0x100170 \
# RUN:   --defsym t24=0x100180 --defsym t25=0x100190 --defsym t26=0x1001a0 \
# RUN:   --defsym t27=0x1001b0 --defsym t28=0x1001c0 --defsym t29=0x1001d0 \
# RUN:   --defsym t30=0x1001e0 --defsym t31=0x1001f0 -o %t
#
# RUN: %readelf -S %t | %filecheck --check-prefix=SEC%xlen %s
# RUN: %objdump -d --mattr=+zcmt --no-show-raw-insn %t \
# RUN:   | %filecheck --check-prefix=DISASM %s
#
## 32 entries * 4 bytes = 0x80; 32 entries * 8 bytes = 0x100.
# SEC4: .riscv.jvt PROGBITS {{[0-9a-f]+}} {{[0-9a-f]+}} 000080 {{[0-9a-f]+}} AX
# SEC8: .riscv.jvt PROGBITS {{[0-9a-f]+}} {{[0-9a-f]+}} 000100 {{[0-9a-f]+}} AX
#
## Verify some instructions were converted.
# DISASM: cm.jt

.global _start
.p2align 3
_start:
## Use enough repetitions per target so that the savings (2 bytes per tail on
## RV64 after jal relaxation) exceed the table entry cost (8 bytes on RV64).
.altmacro
.macro iota n, i=0
.if \n-\i
  .rept 6
  tail t\i
  .endr
  iota \n, %(\i+1)
.endif
.endm

iota 32
