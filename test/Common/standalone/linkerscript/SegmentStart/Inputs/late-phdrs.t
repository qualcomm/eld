PHDRS
{
  load PT_LOAD;
}
SECTIONS
{
  __executable_start = 0;
  . = 0x11000;
  .text : { *(.text*) } :load
  .ARM.exidx : { *(.ARM.exidx*) } :load
  . = 0x31000;
  .data : { *(.data*) } :load
  . = 0x51000;
  .bss : { *(.bss*) } :load
}
ASSERT(ADDR(.text) == expected_text, "late SEGMENT_START forced text address")
ASSERT(ADDR(.data) == expected_data, "late SEGMENT_START forced data address")
ASSERT(ADDR(.bss) == expected_bss, "late SEGMENT_START forced bss address")
ASSERT(SEGMENT_START("text", 0) == 0x20000, "incorrect text segment override")
ASSERT(SEGMENT_START("data", 0) == 0x40000, "incorrect data segment override")
ASSERT(SEGMENT_START("bss", 0) == 0x60000, "incorrect bss segment override")
