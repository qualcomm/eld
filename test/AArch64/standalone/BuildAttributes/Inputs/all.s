  .text
  .globl _start
_start:
  ret

  .aeabi_subsection aeabi_feature_and_bits, optional, uleb128
  .aeabi_attribute Tag_Feature_BTI, 1
  .aeabi_attribute Tag_Feature_PAC, 1
  .aeabi_attribute Tag_Feature_GCS, 1
