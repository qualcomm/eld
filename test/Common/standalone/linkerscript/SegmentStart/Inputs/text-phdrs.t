PHDRS
{
  load PT_LOAD FILEHDR PHDRS;
}
EXTERN(__executable_start)
SECTIONS
{
  PROVIDE(__executable_start = SEGMENT_START("text-segment", 0));
  . = SEGMENT_START("text-segment", 0) + SIZEOF_HEADERS;
  .text : { *(.text*) } :load
  .data : { *(.data*) } :load
  .bss : { *(.bss*) } :load
}
ASSERT(__executable_start == expected_base, "incorrect text segment base")
ASSERT(ADDR(.text) > expected_base, "missing ELF headers")
ASSERT(ADDR(.text) < expected_base + 0x1000, "incorrect text section address")
