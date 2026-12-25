.text
empty:
  .cfi_startproc
  .cfi_endproc

.globl _start
_start:
  .cfi_startproc
  ret
  .cfi_endproc
