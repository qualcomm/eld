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
.globl i
i:
  ret

  .aeabi_subsection aeabi_feature_and_bits, optional, uleb128
  .aeabi_attribute Tag_Feature_BTI, 1
  .aeabi_attribute Tag_Feature_PAC, 1
  .aeabi_attribute Tag_Feature_GCS, 0
