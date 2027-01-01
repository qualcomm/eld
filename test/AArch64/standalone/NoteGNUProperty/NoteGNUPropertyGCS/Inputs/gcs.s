.section ".note.gnu.property", "a"
.p2align 3
.long 4
.long 0x10
.long 0x5        // NT_GNU_PROPERTY_TYPE_0
.asciz "GNU"
.long 0xc0000000 // GNU_PROPERTY_AARCH64_FEATURE_1_AND
.long 4
.long 7          // BTI | PAC | GCS
.long 0

.text
.globl _start
_start:
  ret
