# .text.a comes first, so "empty" and "_start" share an address. The FDE of
# "_start" is the first one in .eh_frame.
.section .text.a,"ax",@progbits

.section .text.b,"ax",@progbits
.globl _start
_start:
  .cfi_startproc
  ret
  .cfi_endproc

.section .text.a,"ax",@progbits
empty:
  .cfi_startproc
  .cfi_endproc
