//===- ELFObjectWriter.h---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//
#ifndef ELD_WRITERS_ELFOBJECTWRITER_H
#define ELD_WRITERS_ELFOBJECTWRITER_H
#include "eld/PluginAPI/Expected.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/MemoryRegion.h"
#include "llvm/Support/FileOutputBuffer.h"

namespace eld {

class Module;
class LinkerConfig;
class FragmentLinker;
class Relocation;
class ELFSection;
class Output;

/** \class ELFObjectWriter
 *  \brief ELFObjectWriter writes the target-independent parts of object files.
 *  ELFObjectWriter reads a ELDFile and writes into raw_ostream
 *
 */
class ELFObjectWriter {
public:
  ELFObjectWriter(LinkerConfig &LinkConfig, Module &LinkModule);

  ~ELFObjectWriter();

  std::error_code writeObject(llvm::FileOutputBuffer &CurOutput);

  // write timing stats into .note.qc.timing when --emit-timing-stats-in-output
  // enabled
  void writeLinkTimeStats(uint64_t StartTime, uint64_t Duration);

  // Helper function, also used by compression.
  eld::Expected<void> writeRegion(ELFSection *Section, MemoryRegion &Region);

  template <typename ELFT> uint64_t getOutputSize() const;

  eld::Expected<void> writeSection(llvm::FileOutputBuffer &Output,
                                   ELFSection *Section);
  uint64_t compressDebugSections(llvm::FileOutputBuffer &Output);

private:
  // writeELFHeader - emit ElfXX_Ehdr
  template <typename ELFT>
  void writeELFHeader(llvm::FileOutputBuffer &CurOutput) const;

  uint64_t getEntryPoint() const;

  // emitSectionHeader - emit ElfXX_Shdr
  template <typename ELFT>
  void emitSectionHeader(llvm::FileOutputBuffer &CurOutput) const;

  // emitProgramHeader - emit ElfXX_Phdr
  template <typename ELFT>
  void emitProgramHeader(llvm::FileOutputBuffer &Output) const;

  // emitShStrTab - emit .shstrtab
  void emitShStrTab(ELFSection *StringTable, llvm::FileOutputBuffer &Output);

  template <typename ELFT>
  void emitRelocation(ELFSection *CurSection, MemoryRegion &CurRegion,
                      bool IsDyn) const;

  // emitRel - emit ElfXX_Rel
  template <typename ELFT>
  void emitRel(ELFSection *S, MemoryRegion &CurRegion, bool IsDyn) const;

  // emitRela - emit ElfXX_Rela
  template <typename ELFT>
  void emitRela(ELFSection *S, MemoryRegion &CurRegion, bool IsDyn) const;

  // getSectEntrySize - compute ElfXX_Shdr::sh_entsize
  template <typename ELFT>
  uint64_t getSectEntrySize(const ELFSection &Section) const;

  // getSectLink - compute ElfXX_Shdr::sh_link
  uint64_t getSectLink(const ELFSection &Section) const;

  // getSectInfo - compute ElfXX_Shdr::sh_info
  uint64_t getSectInfo(const ELFSection &Section) const;

  template <typename ELFT> uint64_t getLastStartOffset() const;
  template <typename ELFT>
  uint64_t compressDebugSectionsImpl(llvm::FileOutputBuffer &Output);

  eld::Expected<void> emitSection(ELFSection *Section,
                                  MemoryRegion &Region) const;

  void emitGroup(ELFSection *S, MemoryRegion &CurRegion);

  bool shouldEmitReloc(const Relocation &Reloc) const;

  // Emit SHT_REL/SHT_RELA relocations
  template <typename ELFT>
  void emitRelocation(typename ELFT::Rel &Entry, Relocation::Type Type,
                      uint32_t SymbolIndex, uint64_t Offset) const;

  template <typename ELFT>
  void emitRelocation(typename ELFT::Rela &Entry, Relocation::Type Type,
                      uint32_t SymbolIndex, uint64_t Offset,
                      int64_t Addend) const;

private:
  LinkerConfig &getConfig() const { return LinkConfig; }
  Module &getModule() const { return LinkModule; }

  LinkerConfig &LinkConfig;
  Module &LinkModule;
};

} // namespace eld

#endif
