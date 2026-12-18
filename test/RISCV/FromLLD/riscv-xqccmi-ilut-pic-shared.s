## ELD supports ILUT in PIEs and currently rejects it for shared libraries.
## PIC code derives the double-entry count from two section-relative symbols.
#
# REQUIRES: riscv32
#
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi --defsym TABLE_KIND=3 %s -o %t.o
# RUN: %link %linkopts --relax-ilut -pie --no-emit-relocs %t.o -o %t.pie
# RUN: %readelf -h %t.pie | %filecheck --check-prefix=HEADER %s
# RUN: %readelf -r %t.pie | %filecheck --check-prefix=RELOCS %s
# RUN: %readelf -s %t.pie | %filecheck --check-prefix=MIXED --implicit-check-not='__ilut_dec$' %s
# RUN: %readelf -s %t.pie > %t.pic.txt
# RUN: %objdump -d --section=.text -M no-aliases \
# RUN:   --mattr=+experimental-xqccmi --no-show-raw-insn %t.pie \
# RUN:   >> %t.pic.txt
# RUN: %filecheck --check-prefix=PIC %s < %t.pic.txt
# RUN: %not %link %linkopts --relax-ilut -shared %t.o -o %t.so 2>&1 \
# RUN:   | %filecheck --check-prefix=SHARED %s
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi --defsym TABLE_KIND=4 %s -o %t.no.o
# RUN: %link %linkopts --relax-ilut --no-relax-ilut -shared %t.no.o -o %t.no.so
# RUN: %link %linkopts --no-relax-ilut --relax-ilut -pie %t.o -o %t.last.pie
#
## The boundary is the base for tables with no double entries, and the end
## of the table when every entry is double. It is also defined for empty tables.
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi --defsym TABLE_KIND=0 %s -o %t.empty.o
# RUN: %link %linkopts --relax-ilut -pie %t.empty.o -o %t.empty
# RUN: %readelf -s %t.empty | %filecheck --check-prefix=EMPTY --implicit-check-not='__ilut_dec$' %s
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi --defsym TABLE_KIND=1 %s -o %t.single.o
# RUN: %link %linkopts --relax-ilut -pie %t.single.o -o %t.single
# RUN: %readelf -s %t.single | %filecheck --check-prefix=SINGLE --implicit-check-not='__ilut_dec$' %s
# RUN: %llvm-mc -filetype=obj -triple=riscv32-unknown-elf \
# RUN:   -mattr=+relax,+experimental-xqccmi --defsym TABLE_KIND=2 %s -o %t.double.o
# RUN: %link %linkopts --relax-ilut -pie %t.double.o -o %t.double
# RUN: %readelf -s %t.double | %filecheck --check-prefix=DOUBLE --implicit-check-not='__ilut_dec$' %s
#
# SHARED: Xqccmi instruction lookup table relaxation is not supported for shared libraries
# HEADER: Type: DYN
# RELOCS: There are no relocations in this file.
#
# MIXED-DAG: [[#%x,BASE:]]    12 OBJECT  GLOBAL HIDDEN    [[#SECTION:]] __ilut_base$
# MIXED-DAG: [[#%x,BASE+8]]     0 NOTYPE  GLOBAL HIDDEN    [[#SECTION]] __ilut_de_end$
# EMPTY-DAG: [[#%x,EMPTY_BASE:]]     0 OBJECT  GLOBAL HIDDEN  ABS __ilut_base$
# EMPTY-DAG: [[#%x,EMPTY_BASE]]     0 NOTYPE  GLOBAL HIDDEN  ABS __ilut_de_end$
# SINGLE-DAG: [[#%x,SINGLE_BASE:]]     4 OBJECT  GLOBAL HIDDEN    [[#SINGLE_SECTION:]] __ilut_base$
# SINGLE-DAG: [[#%x,SINGLE_BASE]]     0 NOTYPE  GLOBAL HIDDEN    [[#SINGLE_SECTION]] __ilut_de_end$
# DOUBLE-DAG: [[#%x,DOUBLE_BASE:]]     8 OBJECT  GLOBAL HIDDEN    [[#DOUBLE_SECTION:]] __ilut_base$
# DOUBLE-DAG: [[#%x,DOUBLE_BASE+8]]     0 NOTYPE  GLOBAL HIDDEN    [[#DOUBLE_SECTION]] __ilut_de_end$
#
# PIC-DAG: [[#%x,PIC_BASE:]]    12 OBJECT  GLOBAL HIDDEN    {{.*}} __ilut_base$
# PIC-DAG: [[#%x,PIC_END:]]     0 NOTYPE  GLOBAL HIDDEN    {{.*}} __ilut_de_end$
# PIC-LABEL: <_start>:
# PIC: [[#%x,BASE_PC:]]: auipc t0, 0x0
# PIC-NEXT: addi t0, t0, 0x[[#%x,PIC_BASE-BASE_PC]]
# PIC: [[#%x,END_PC:]]: auipc t1, 0x0
# PIC-NEXT: addi t1, t1, 0x[[#%x,PIC_END-END_PC]]
# PIC-NEXT: sub t1, t1, t0
# PIC-NEXT: srli t1, t1, 0x3
# PIC: qc.cm.ilut 0x0
# PIC: qc.cm.ilut 0x1

.text
.globl _start
.option norvc
_start:
.if TABLE_KIND != 4
  lla t0, __ilut_base$
  lla t1, __ilut_de_end$
  sub t1, t1, t0
  srli t1, t1, 3
.endif

.if TABLE_KIND & 2
  .rept 5
  addi a0, a0, 1
  addi a1, a1, 2
  .endr
  jal zero, 0
.endif
.if TABLE_KIND & 1
  .rept 5
  addi a2, a2, 3
  jal zero, 0
  .endr
.endif
  ret
