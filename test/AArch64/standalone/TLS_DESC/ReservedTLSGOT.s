## A prior absolute relocation must not prevent a local TLS symbol from
## recording the GOT entry allocated for its IE or TLSDESC references.

# RUN: %llvm-mc -filetype=obj %s -o %t.o
# RUN: %link %linkopts -shared --no-threads %t.o -o %t.serial.so
# RUN: %link %linkopts -shared --threads --thread-count=4 %t.o -o %t.parallel.so
# RUN: %link %linkopts -pie --no-threads %t.o -o %t.serial.pie
# RUN: %link %linkopts -pie --threads --thread-count=4 %t.o -o %t.parallel.pie
# RUN: %diff %t.serial.so %t.parallel.so
# RUN: %diff %t.serial.pie %t.parallel.pie
# RUN: %readelf --dyn-relocations %t.parallel.so | %filecheck %s --check-prefix=IE
# RUN: %readelf --dyn-relocations %t.parallel.so | %filecheck %s --check-prefix=DESC

# IE-COUNT-1: R_AARCH64_TLS_TPREL64
# IE-NOT: R_AARCH64_TLS_TPREL64
# DESC-COUNT-1: R_AARCH64_TLSDESC
# DESC-NOT: R_AARCH64_TLSDESC

.section .refs,"aw",@progbits
.xword tls_ie
.xword tls_desc

.section .code,"ax",@progbits
.globl _start
_start:
.rept 2
  adrp x0, :gottprel:tls_ie
  ldr x0, [x0, :gottprel_lo12:tls_ie]
  adrp x0, :tlsdesc:tls_desc
  ldr x1, [x0, :tlsdesc_lo12:tls_desc]
  add x0, x0, :tlsdesc_lo12:tls_desc
  .tlsdesccall tls_desc
  blr x1
.endr
  ret

.section .tdata,"awT",@progbits
.local tls_ie, tls_desc
.type tls_ie,@tls_object
tls_ie:
.xword 1
.type tls_desc,@tls_object
tls_desc:
.xword 2
