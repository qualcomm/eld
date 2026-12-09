/* Loadable dynamic-executable layout (based on RelRO/Inputs/relro_phdrs.t)
 * with two PT_TLS segments. The first, ph_tls_empty, holds only the empty
 * .tdata.empty section at a page boundary. The second, ph_tls, holds the
 * real .tdata and .tbss, with .tdata 0x10 bytes past the page boundary, so
 * the two segments have different p_vaddr % p_align.
 */
PHDRS {
  ph_phdr   PT_PHDR      PHDRS;
  ph_interp PT_INTERP;
  ph_text   PT_LOAD      FILEHDR PHDRS FLAGS(5);
  ph_data   PT_LOAD      FLAGS(6);
  ph_tls_empty PT_TLS;
  ph_tls    PT_TLS;
  ph_relro  PT_GNU_RELRO;
  ph_note   PT_NOTE;
  ph_dyn    PT_DYNAMIC;
}
SECTIONS {
  .interp     : { *(.interp) }                             :ph_interp :ph_text
  .note.ABI-tag : { *(.note.ABI-tag) }                     :ph_note :ph_text
  .note.gnu.build-id : { *(.note.gnu.build-id) }           :ph_note :ph_text
  .note.eld.run : { *(.note.eld.run) }                     :ph_note :ph_text
  .dynsym     : { *(.dynsym) }                             :ph_text
  .dynstr     : { *(.dynstr) }                             :ph_text
  .gnu.version   : { *(.gnu.version) }                    :ph_text
  .gnu.version_d : { *(.gnu.version_d) }                  :ph_text
  .gnu.version_r : { *(.gnu.version_r) }                  :ph_text
  .gnu.hash   : { *(.gnu.hash) }                           :ph_text
  .rel.dyn    : { *(.rel.dyn) }                            :ph_text
  .rela.dyn   : { *(.rela.dyn) }                           :ph_text
  .rel.plt    : { *(.rel.plt) }                            :ph_text
  .rela.plt   : { *(.rela.plt) }                           :ph_text
  .init       : { *(.init) }                               :ph_text
  .plt        : { *(.plt*) }                               :ph_text
  . = ALIGN(4K);
  .text       : { *(.text*) }                :ph_text
  .fini       : { *(.fini) }                               :ph_text
  .rodata     : { *(.rodata*) }                            :ph_text
  .eh_frame   : { *(.eh_frame*) }                          :ph_text
  .ARM.exidx  : { *(.ARM.exidx*) }                         :ph_text
  . = ALIGN(4K);
  .tdata.empty : { *(.tdata.empty) }                       :ph_tls_empty :ph_data
  .tdata (. + 0x10) : { *(.tdata*) }                       :ph_tls :ph_data
  .tbss       : { *(.tbss*) }                              :ph_tls :ph_data
  .init_array : { KEEP(*(.init_array*)) }    :ph_relro :ph_data
  .fini_array : { KEEP(*(.fini_array*)) }                  :ph_relro :ph_data
  .dynamic    : { *(.dynamic) }                            :ph_relro :ph_data :ph_dyn
  .got        : { *(.got) }                                :ph_relro :ph_data
  . = ALIGN(4K);
  .got.plt    : { *(.got.plt) }              :ph_data
  __global_pointer$ = .;
  .data       : { *(.data*) }                              :ph_data
  .bss        : { *(.bss*) *(COMMON) }                     :ph_data
}
