EXTERN(__executable_start)
SECTIONS
{
  __executable_start = SEGMENT_START("text", 0x10000);
  . = __executable_start + 0x1000;
  .text : { *(.text*) }
  .ARM.exidx : { *(.ARM.exidx*) }
  . = SEGMENT_START("data", 0x30000) + 0x1000;
  .data : { *(.data*) }
  . = SEGMENT_START("bss", 0x50000) + 0x1000;
  .bss : { *(.bss*) }
}
ASSERT(ADDR(.text) == expected_text, "incorrect text section address")
ASSERT(ADDR(.data) == expected_data, "incorrect data section address")
ASSERT(ADDR(.bss) == expected_bss, "incorrect bss section address")
ASSERT(SEGMENT_START("text-segment", 0x1234) == 0x1234,
       "text must not override text-segment")
ASSERT(SEGMENT_START("data-segment", 0x1234) == 0x1234,
       "data must not override data-segment")
ASSERT(SEGMENT_START("bss-segment", 0x1234) == 0x1234,
       "bss must not override bss-segment")
ASSERT(SEGMENT_START(".text", 0x1234) == 0x1234,
       "section-start must not override SEGMENT_START")
