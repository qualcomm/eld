/* The empty TLS segment starts at a page boundary; the real TLS image
 * starts 0x10 bytes later, giving the two segments different alignment
 * residues. Unrelated sections use orphan placement.
 */
PHDRS {
  ph_phdr   PT_PHDR      PHDRS;
  ph_interp PT_INTERP;
  ph_text   PT_LOAD      FILEHDR PHDRS FLAGS(5);
  ph_data   PT_LOAD      FLAGS(6);
  ph_tls_empty PT_TLS;
  ph_tls    PT_TLS;
  ph_dyn    PT_DYNAMIC;
}
SECTIONS {
  .interp     : { *(.interp) }                             :ph_interp :ph_text
  .note       : { *(.note*) }                             :ph_text
  .text       : { *(.text* .init .fini .rodata*) }          :ph_text
  .ARM.exidx  : { *(.ARM.exidx*) }                         :ph_text
  /* Keep these out of orphan placement: .tdata.empty inherits the order of
   * the preceding section, so they would land after it in ph_tls_empty. */
  .eh_frame_hdr : { *(.eh_frame_hdr) }                     :ph_text
  .eh_frame   : { KEEP(*(.eh_frame)) }                     :ph_text
  . = ALIGN(4K);
  .tdata.empty : { *(.tdata.empty) }                       :ph_tls_empty :ph_data
  .tdata (. + 0x10) : { *(.tdata*) }                       :ph_tls :ph_data
  .tbss       : { *(.tbss*) }                              :ph_tls :ph_data
  .dynamic    : { *(.dynamic) }                            :ph_data :ph_dyn
  .data       : {
    *(.data*) *(.got*)
    KEEP(*(.init_array*)) KEEP(*(.fini_array*))
  } :ph_data
  .bss        : { *(.bss*) *(COMMON) }                     :ph_data
}
