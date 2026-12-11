PHDRS
{
  load PT_LOAD;
}
EXTERN(__executable_start)
SECTIONS
{
  __executable_start = SEGMENT_START("text", 0x10000);
  . = __executable_start + 0x1000;
  .text : { *(.text*) } :load
  .ARM.exidx : { *(.ARM.exidx*) } :load
  . = SEGMENT_START("data", 0x30000) + 0x1000;
  .data : { *(.data*) } :load
  . = SEGMENT_START("bss", 0x50000) + 0x1000;
  .bss : { *(.bss*) } :load
}
ASSERT(ADDR(.text) == expected_text, "incorrect text section address")
ASSERT(ADDR(.data) == expected_data, "incorrect data section address")
ASSERT(ADDR(.bss) == expected_bss, "incorrect bss section address")
