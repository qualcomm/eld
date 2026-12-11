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
PROVIDE(provided_text = ABSOLUTE((+SEGMENT_START("text", MAX(0, MIN(1, 2))))) + 0);
PROVIDE_HIDDEN(provided_data = 1 ? SEGMENT_START("data", 0) : 0);
PROVIDE(provided_bss = MAX(SEGMENT_START("bss", 0), LOG2CEIL(1)));
PROVIDE(provided_entry = provided_text + provided_data + provided_bss);
ASSERT(ADDR(.text) == expected_text, "incorrect PROVIDE text consumption")
ASSERT(ADDR(.data) == expected_data, "incorrect PROVIDE data consumption")
ASSERT(ADDR(.bss) == expected_bss, "incorrect PROVIDE bss consumption")
