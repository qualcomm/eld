EXTERN(__executable_start)
PROVIDE(default_base = 0x1234);
SECTIONS
{
  PROVIDE(__executable_start = SEGMENT_START("text-segment", 0x10000));
  . = SEGMENT_START("text-segment", 0x10000) + SIZEOF_HEADERS;
  .text : { *(.text*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) }
}
ASSERT(__executable_start == expected_base, "incorrect text segment base")
ASSERT(ADDR(.text) > expected_base, "missing ELF headers")
ASSERT(ADDR(.text) < expected_base + 0x1000, "incorrect text section address")
ASSERT(SEGMENT_START("unknown", default_base + 0x10) == 0x1244,
       "incorrect unknown segment default")
ASSERT(SEGMENT_START("text", 0x5678) == 0x5678,
       "text-segment must not override text")
