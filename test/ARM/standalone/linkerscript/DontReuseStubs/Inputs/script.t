SECTIONS {
  /* Keep both callers in one section so stub reuse is considered. */
  .start : { *(.text.start) *(.text.car) }
  /* Keep the target out of range without padding the output section. */
  .far 0x80000000 : { *(.text.foo) }
}
