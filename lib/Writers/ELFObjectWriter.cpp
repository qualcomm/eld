//===- ELFObjectWriter.cpp-------------------------------------------------===//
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
#include "eld/Writers/ELFObjectWriter.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/FillFragment.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Fragment/GNUVerDefFragment.h"
#include "eld/Fragment/GNUVerNeedFragment.h"
#endif
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/StringFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Fragment/TimingFragment.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Plugin/PluginManager.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/Relocator.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/Compression.h"
#include "llvm/Support/ErrorHandling.h"

#include <algorithm>

using namespace llvm;
using namespace llvm::ELF;
using namespace eld;

namespace {
struct CompressedDebugSection {
  ELFSection *section;
  llvm::SmallVector<uint8_t, 0> contents;
  uint64_t oldOffset;
  uint64_t oldSize;
};
} // namespace

//===----------------------------------------------------------------------===//
// ELFObjectWriter
//===----------------------------------------------------------------------===//
ELFObjectWriter::ELFObjectWriter(LinkerConfig &LinkConfig, Module &LinkModule)
    : LinkConfig(LinkConfig), LinkModule(LinkModule) {}

ELFObjectWriter::~ELFObjectWriter() = default;

eld::Expected<void>
ELFObjectWriter::writeSection(llvm::FileOutputBuffer &Output,
                              ELFSection *Section) {
  MemoryRegion Region;
  // Request output region
  switch (Section->getKind()) {
  case LinkerSectionKind::Note:
    if (!Section->hasSectionData())
      return {};
    LLVM_FALLTHROUGH;
  case LinkerSectionKind::Regular:
  case LinkerSectionKind::Internal:
  case LinkerSectionKind::Common:
  case LinkerSectionKind::DynamicRelocation:
  case LinkerSectionKind::Group:
  case LinkerSectionKind::MetaData:
  case LinkerSectionKind::OutputSectData:
  case LinkerSectionKind::Relocation:
  case LinkerSectionKind::Target:
  case LinkerSectionKind::Debug:
  case LinkerSectionKind::MergeStr:
  case LinkerSectionKind::GCCExceptTable:
  case LinkerSectionKind::EhFrame:
  case LinkerSectionKind::SFrame:
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  case LinkerSectionKind::SymbolVersion:
#endif
  case LinkerSectionKind::Timing: {
    const ELFSection *OutputSection = Section->getOutputELFSection();
    if (OutputSection->isNoBits())
      return {};
    Region = getModule().getBackend().getFileOutputRegion(
        Output, OutputSection->getOffset(), OutputSection->getSize());
    if (Region.size() == 0) {
      return {};
    }
  } break;

  case LinkerSectionKind::Null:
  case LinkerSectionKind::NamePool:
  case LinkerSectionKind::Version:
  case LinkerSectionKind::StackNote:
  case LinkerSectionKind::Discard:
  case LinkerSectionKind::EhFrameHdr:
  case LinkerSectionKind::GNUProperty:
    // Ignore these sections
    return {};
  default:
    getConfig().raise(Diag::unsupported_section_kind)
        << static_cast<unsigned>(Section->getKind()) << Section->getName();
    return {};
  }
  eld::Expected<void> ExpWrite = writeRegion(Section, Region);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpWrite);
  return {};
}

eld::Expected<void> ELFObjectWriter::writeRegion(ELFSection *Section,
                                                 MemoryRegion &Region) {
  if (Section->isNoBits())
    return {};
  if (Section->isIgnore())
    return {};
  if (Section->isDiscard())
    return {};
  // Write out sections with data
  switch (Section->getKind()) {
  case LinkerSectionKind::GCCExceptTable:
  case LinkerSectionKind::Regular:
  case LinkerSectionKind::Common:
  case LinkerSectionKind::Internal:
  case LinkerSectionKind::MetaData:
  case LinkerSectionKind::OutputSectData:
  case LinkerSectionKind::Debug:
  case LinkerSectionKind::Note:
  case LinkerSectionKind::MergeStr:
  case LinkerSectionKind::EhFrame:
  case LinkerSectionKind::SFrame:
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  case LinkerSectionKind::SymbolVersion:
#endif
  case LinkerSectionKind::Timing: {
    eld::Expected<void> ExpEmit = emitSection(Section, Region);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpEmit);
    break;
  }
  case LinkerSectionKind::DynamicRelocation: {
    // sort relocation for the benefit of the dynamic linker.
    getModule().getBackend().sortRelocation(*Section);
    if (getConfig().getTargetOptions().is32Bits())
      emitRelocation<llvm::object::ELF32LE>(Section, Region, true);
    if (getConfig().getTargetOptions().is64Bits())
      emitRelocation<llvm::object::ELF64LE>(Section, Region, true);
    break;
  }
  case LinkerSectionKind::Relocation: {
    if (getConfig().getTargetOptions().is32Bits())
      emitRelocation<llvm::object::ELF32LE>(Section, Region, false);
    if (getConfig().getTargetOptions().is64Bits())
      emitRelocation<llvm::object::ELF64LE>(Section, Region, false);
    break;
  }
  case LinkerSectionKind::Target: {
    auto ExpEmit = getModule().getBackend().emitSection(Section, Region);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpEmit);
  } break;
  case LinkerSectionKind::Group:
    emitGroup(Section, Region);
    break;
  default:
    llvm_unreachable("invalid section kind");
  }
  return {};
}

void ELFObjectWriter::writeLinkTimeStats(uint64_t StartTime,
                                         uint64_t Duration) {
  getModule().getBackend().getTimingFragment()->setData(StartTime, Duration);
}

std::error_code
ELFObjectWriter::writeObject(llvm::FileOutputBuffer &CurOutput) {
  bool IsDynobj = getConfig().isSharedLibraryOrPIE();
  bool IsExec = getConfig().isNonPIEExecutable();
  bool IsBinary = getConfig().isBinaryOutput();
  bool IsObject = getConfig().isLinkPartial();

  assert(IsDynobj || IsExec || IsBinary || IsObject);

  if (IsDynobj || IsExec) {
    // Dynamic sections are now emitted by their fragments during the regular
    // section-writing loop, with entries applied by DynamicFragment::emit()
  }

  if (IsObject || IsDynobj || IsExec) {
    // Write out name pool sections: .symtab, .strtab
    auto E = getModule().getBackend().emitRegNamePools(CurOutput);
    if (!E) {
      getConfig().getDiagEngine()->raiseDiagEntry(std::move(E.error()));
      return make_error_code(std::errc::no_such_file_or_directory);
    }
  }

  {
    PluginManager &PM = getModule().getPluginManager();
    getModule().setLinkState(LinkState::ActBeforeWritingOutput);
    if (!PM.callActBeforeWritingOutputHook()) {
      // Return generic error-code. Actual error is already reported!
      return make_error_code(std::errc::not_supported);
    }
  }

  if (IsBinary) {
    // Iterate over the loadable segments and write the corresponding sections
    for (auto *Seg :
         getModule().getBackend().getELFSegmentTable().getSegmentRange()) {
      if (llvm::ELF::PT_LOAD == Seg->getType()) {
        for (auto Sect = Seg->begin(), SectEnd = Seg->end(); Sect != SectEnd;
             ++Sect) {
          eld::Expected<void> ExpWrite =
              writeSection(CurOutput, (*Sect)->getSection());
          if (!ExpWrite) {
            getConfig().raiseDiagEntry(std::move(ExpWrite.error()));
            // FIXME: Change return type of this function from std::error_code
            // to eld::Expected<void>.
            // Return generic error-code. The actual error is already reported.
            return make_error_code(std::errc::not_supported);
          }
        }
      }
    }
  } else {
    eld::RegisterTimer T("Emit Regular ELF Sections", "Emit Output File",
                         getConfig().getOptions().printTimingStats());
    // Write out regular ELF sections
    Module::iterator Sect, SectEnd = getModule().end();
    for (Sect = getModule().begin(); Sect != SectEnd; ++Sect) {
      OutputSectionEntry *E = (*Sect)->getOutputSection();
      for (auto &InputRule : *E) {
        eld::Expected<void> ExpWrite =
            writeSection(CurOutput, InputRule->getSection());
        if (!ExpWrite) {
          getConfig().raiseDiagEntry(std::move(ExpWrite.error()));
          // FIXME: Change return type of this function from std::error_code
          // to eld::Expected<void>.
          // Return generic error-code. The actual error is already reported.
          return make_error_code(std::errc::not_supported);
        }
      }
    }
    for (Sect = getModule().begin(); Sect != SectEnd; ++Sect) {
      eld::Expected<void> ExpWrite = writeSection(CurOutput, *Sect);
      if (!ExpWrite) {
        getConfig().raiseDiagEntry(std::move(ExpWrite.error()));
        // FIXME: Change return type of this function from std::error_code
        // to eld::Expected<void>.
        // Return generic error-code. The actual error is already reported.
        return make_error_code(std::errc::not_supported);
      }
    }

    emitShStrTab(getModule().getBackend().getShStrTab(), CurOutput);

    if (getConfig().getTargetOptions().is32Bits()) {
      // Write out ELF header
      // Write out section header table
      writeELFHeader<llvm::object::ELF32LE>(CurOutput);
      if (IsDynobj || IsExec)
        emitProgramHeader<llvm::object::ELF32LE>(CurOutput);

      emitSectionHeader<llvm::object::ELF32LE>(CurOutput);
    } else if (getConfig().getTargetOptions().is64Bits()) {
      // Write out ELF header
      // Write out section header table
      writeELFHeader<llvm::object::ELF64LE>(CurOutput);
      if (IsDynobj || IsExec)
        emitProgramHeader<llvm::object::ELF64LE>(CurOutput);

      emitSectionHeader<llvm::object::ELF64LE>(CurOutput);
    }
  }

  return std::error_code();
}

uint64_t
ELFObjectWriter::compressDebugSections(llvm::FileOutputBuffer &Output) {
  // Compression runs after the normal writer has emitted all sections. This
  // gives the compressor the final section contents and allows it to rewrite
  // the file layout only when a section becomes smaller.
  if (getConfig().getOptions().getCompressDebugSections() ==
          llvm::DebugCompressionType::None ||
      getConfig().isBinaryOutput())
    return Output.getBufferSize();
  if (getConfig().getTargetOptions().is32Bits())
    return compressDebugSectionsImpl<llvm::object::ELF32LE>(Output);
  return compressDebugSectionsImpl<llvm::object::ELF64LE>(Output);
}

template <typename ELFT>
uint64_t
ELFObjectWriter::compressDebugSectionsImpl(llvm::FileOutputBuffer &Output) {
  using Elf_Chdr = typename ELFT::Chdr;
  const llvm::DebugCompressionType type =
      getConfig().getOptions().getCompressDebugSections();
  // ELF stores the compression algorithm in Chdr::ch_type. The payload that
  // follows the header is produced by LLVM's matching compression backend.
  const uint32_t chType = type == llvm::DebugCompressionType::Zlib
                              ? llvm::ELF::ELFCOMPRESS_ZLIB
                              : llvm::ELF::ELFCOMPRESS_ZSTD;

  // Loadable sections keep their assigned file offsets. Debug sections must
  // follow them so that shrinking debug data cannot move an allocatable
  // section or invalidate program-header offsets.
  uint64_t lastAllocEnd = 0;
  for (ELFSection *section : getModule().getSectionTable())
    if (section->isAlloc() && !section->isNoBits())
      lastAllocEnd =
          std::max(lastAllocEnd, section->getOffset() + section->getSize());

  llvm::SmallVector<CompressedDebugSection, 0> sections;
  for (ELFSection *section : getModule().getSectionTable()) {
    // ELF debug compression applies to non-allocatable .debug_* sections.
    // Empty sections and NOBITS sections have no bytes to compress.
    if (section->isAlloc() || section->isNoBits() || !section->getSize() ||
        !llvm::StringRef(section->getName()).starts_with(".debug_"))
      continue;
    if (section->getOffset() < lastAllocEnd) {
      getConfig().raise(Diag::debug_compression_after_alloc)
          << section->getName();
      return Output.getBufferSize();
    }

    llvm::SmallVector<uint8_t, 0> payload;
    // Read the already emitted bytes directly from the output buffer. This
    // avoids reconstructing a section from fragments after layout is final.
    llvm::ArrayRef<uint8_t> input(
        Output.getBufferStart() + section->getOffset(), section->getSize());
    llvm::compression::compress(llvm::compression::Params(type), input,
                                payload);

    // A compressed ELF section starts with Chdr. It identifies the format and
    // records the original size and alignment required by a decompressor.
    // Keep the original contents if that header and the payload are not
    // smaller than the uncompressed section.
    if (sizeof(Elf_Chdr) + payload.size() >= section->getSize())
      continue;

    CompressedDebugSection entry{
        section, {}, section->getOffset(), section->getSize()};
    // The replacement bytes are laid out as [Chdr][compressed payload]. The
    // section size is changed later when these bytes replace the original
    // contents in the rebuilt output buffer.
    entry.contents.assign(sizeof(Elf_Chdr) + payload.size(), 0);
    auto *header = reinterpret_cast<Elf_Chdr *>(entry.contents.data());
    header->ch_type = chType;
    header->ch_size = section->getSize();
    header->ch_addralign = section->getAddrAlign();
    std::copy(payload.begin(), payload.end(),
              entry.contents.begin() + sizeof(Elf_Chdr));
    sections.push_back(std::move(entry));
  }
  if (sections.empty())
    return Output.getBufferSize();

  // The module's section table is not required to be in file-offset order.
  // Sort the replacements before rebuilding the output so every reduction is
  // applied before the following section is placed.
  std::sort(
      sections.begin(), sections.end(),
      [](const CompressedDebugSection &lhs, const CompressedDebugSection &rhs) {
        return lhs.oldOffset < rhs.oldOffset;
      });

  llvm::SmallVector<ELFSection *, 0> fileSections;
  for (ELFSection *section : getModule().getSectionTable())
    if (!section->isNoBits() && section->getSize())
      fileSections.push_back(section);
  // Rebuild every file-backed section in offset order. NOBITS sections do not
  // occupy file bytes and therefore keep their existing file offsets.
  std::sort(fileSections.begin(), fileSections.end(),
            [](const ELFSection *lhs, const ELFSection *rhs) {
              return lhs->getOffset() < rhs->getOffset();
            });

  struct SectionLayout {
    ELFSection *section;
    uint64_t offset;
    uint64_t size;
    uint64_t flags;
    uint64_t align;
  };
  llvm::SmallVector<SectionLayout, 0> originalLayouts;
  // Keep the original layout until the compacted image is known to fit in the
  // output buffer. A failed range or size check must leave the section table
  // unchanged so the caller can continue with the original output.
  for (ELFSection *section : fileSections)
    if (section->getOffset() >= sections.front().oldOffset)
      originalLayouts.push_back({section, section->getOffset(),
                                 section->getSize(), section->getFlags(),
                                 section->getAddrAlign()});

  auto restoreLayouts = [&]() {
    for (const SectionLayout &layout : originalLayouts) {
      layout.section->setOffset(layout.offset);
      layout.section->setSize(layout.size);
      layout.section->setFlags(layout.flags);
      layout.section->setAddrAlign(layout.align);
    }
  };
  auto copyBytes = [](llvm::MutableArrayRef<uint8_t> destination,
                      uint64_t offset, llvm::ArrayRef<uint8_t> source) {
    // Check the destination range before copying. The source ranges come from
    // section offsets in the existing image or from a prepared replacement.
    if (offset > destination.size() ||
        source.size() > destination.size() - offset)
      return false;
    std::copy(source.begin(), source.end(),
              destination.begin() + static_cast<size_t>(offset));
    return true;
  };

  llvm::SmallVector<uint8_t, 0> oldBuffer(Output.getBufferStart(),
                                          Output.getBufferEnd());
  llvm::SmallVector<uint8_t, 0> newBuffer(Output.getBufferSize(), 0);

  // The bytes before the first replacement never move. Copy them unchanged
  // so file headers, padding, and linker-script fill bytes are preserved.
  const uint64_t firstCompressedOffset = sections.front().oldOffset;
  if (firstCompressedOffset > oldBuffer.size())
    return Output.getBufferSize();
  if (!copyBytes(newBuffer, 0,
                 llvm::ArrayRef<uint8_t>(oldBuffer).take_front(
                     static_cast<size_t>(firstCompressedOffset))))
    return Output.getBufferSize();

  // Rebuild the remaining file in offset order. Gaps retain their existing
  // bytes where possible, and each moved section is aligned to sh_addralign.
  uint64_t oldCursor = firstCompressedOffset;
  uint64_t newCursor = firstCompressedOffset;
  size_t compressedIndex = 0;
  for (ELFSection *section : fileSections) {
    const uint64_t oldOffset = section->getOffset();
    if (oldOffset < firstCompressedOffset)
      continue;
    const uint64_t oldSize = section->getSize();
    // A section cannot overlap an earlier file-backed section. It also must
    // describe bytes that are present in the old output buffer.
    if (oldOffset < oldCursor || oldOffset > oldBuffer.size() ||
        oldSize > oldBuffer.size() - oldOffset) {
      restoreLayouts();
      return Output.getBufferSize();
    }

    CompressedDebugSection *entry =
        compressedIndex < sections.size() &&
                sections[compressedIndex].section == section
            ? &sections[compressedIndex]
            : nullptr;
    const uint64_t oldGap = oldOffset - oldCursor;
    // Start with the old gap, then align the next section at its required
    // sh_addralign. Compressed data has byte alignment because Chdr stores
    // the original alignment needed by a decompressor.
    if (newCursor > newBuffer.size() || oldGap > newBuffer.size() - newCursor) {
      restoreLayouts();
      return Output.getBufferSize();
    }
    const uint64_t unalignedOffset = newCursor + oldGap;
    const uint64_t alignment =
        entry ? 1 : std::max<uint64_t>(1, section->getAddrAlign());
    const uint64_t newOffset = llvm::alignTo(unalignedOffset, alignment);
    const uint64_t newSize = entry ? entry->contents.size() : oldSize;
    if (newOffset > newBuffer.size() ||
        newSize > newBuffer.size() - newOffset) {
      restoreLayouts();
      return Output.getBufferSize();
    }

    const uint64_t newGap = newOffset - newCursor;
    // Reuse the original gap bytes for padding and linker-script fills. New
    // padding that is needed only for alignment remains zero initialized.
    const uint64_t copiedGap = std::min(oldGap, newGap);
    if (!copyBytes(newBuffer, newCursor,
                   llvm::ArrayRef<uint8_t>(oldBuffer).slice(
                       static_cast<size_t>(oldCursor),
                       static_cast<size_t>(copiedGap)))) {
      restoreLayouts();
      return Output.getBufferSize();
    }

    if (entry) {
      // Copy the compression header and payload as one replacement. ELF
      // readers use SHF_COMPRESSED to interpret the first bytes as Chdr.
      if (!copyBytes(newBuffer, newOffset, entry->contents)) {
        restoreLayouts();
        return Output.getBufferSize();
      }
      section->setSize(entry->contents.size());
      section->setFlags(section->getFlags() | llvm::ELF::SHF_COMPRESSED);
      // The compressed byte stream has no alignment requirement. The
      // original required alignment is preserved in Chdr::ch_addralign.
      section->setAddrAlign(1);
      ++compressedIndex;
    } else if (!copyBytes(newBuffer, newOffset,
                          llvm::ArrayRef<uint8_t>(oldBuffer).slice(
                              static_cast<size_t>(oldOffset),
                              static_cast<size_t>(oldSize)))) {
      restoreLayouts();
      return Output.getBufferSize();
    }
    // Subsequent sections are placed after this replacement. This is what
    // removes only the bytes saved by compression while retaining required
    // alignment before every file-backed section.
    section->setOffset(newOffset);
    oldCursor = oldOffset + oldSize;
    newCursor = newOffset + newSize;
  }

  const uint64_t finalSize = getOutputSize<ELFT>();
  // The original output buffer cannot grow after it has been created. If new
  // alignment padding would make the compacted layout larger, keep the
  // original image instead of writing beyond the mapped buffer.
  if (finalSize > newBuffer.size()) {
    restoreLayouts();
    return Output.getBufferSize();
  }
  // Emit the compacted image, then regenerate the ELF and section headers so
  // they describe the new file size, section offsets, flags, and alignments.
  std::copy_n(newBuffer.begin(), static_cast<size_t>(finalSize),
              Output.getBufferStart());
  writeELFHeader<ELFT>(Output);
  if (getConfig().isSharedLibraryOrPIE() || getConfig().isNonPIEExecutable())
    emitProgramHeader<ELFT>(Output);
  emitSectionHeader<ELFT>(Output);
  return finalSize;
}

// getOutputSize - count the final output size
template <typename ELFT> uint64_t ELFObjectWriter::getOutputSize() const {
  return getLastStartOffset<ELFT>() +
         sizeof(typename ELFT::Shdr) * getModule().size();
}

// writeELFHeader - emit ElfXX_Ehdr
template <typename ELFT>
void ELFObjectWriter::writeELFHeader(llvm::FileOutputBuffer &CurOutput) const {
  typedef typename ELFT::Ehdr ElfXX_Ehdr;
  typedef typename ELFT::Phdr ElfXX_Phdr;
  typedef typename ELFT::Shdr ElfXX_Shdr;

  // ELF header must start from 0x0
  MemoryRegion Region = getModule().getBackend().getFileOutputRegion(
      CurOutput, 0, sizeof(ElfXX_Ehdr));
  ElfXX_Ehdr *Header = (ElfXX_Ehdr *)Region.begin();

  memcpy(Header->e_ident, ElfMagic, EI_MAG3 + 1);

  Header->e_ident[EI_CLASS] = (!ELFT::Is64Bits) ? ELFCLASS32 : ELFCLASS64;
  Header->e_ident[EI_DATA] = getConfig().getTargetOptions().isLittleEndian()
                                 ? ELFDATA2LSB
                                 : ELFDATA2MSB;
  Header->e_ident[EI_VERSION] = getModule().getBackend().getInfo().ELFVersion();
  Header->e_ident[EI_OSABI] = getModule().getBackend().getInfo().OSABI();
  Header->e_ident[EI_ABIVERSION] =
      getModule().getBackend().getInfo().ABIVersion();

  // FIXME: add processor-specific and core file types.
  const LinkerConfig &Config = getConfig();
  if (Config.isLinkPartial())
    Header->e_type = ET_REL;
  else if (Config.isSharedLibraryOrPIE())
    Header->e_type = ET_DYN;
  else if (Config.isNonPIEExecutable())
    Header->e_type = ET_EXEC;
  else {
    Config.raise(Diag::unsupported_output_file_type)
        << static_cast<unsigned>(Config.getOutputKind());
    Header->e_type = ET_NONE;
  }
  Header->e_machine = getModule().getBackend().getInfo().machine();
  Header->e_version = Header->e_ident[EI_VERSION];
  Header->e_entry = getEntryPoint();

  if (!getConfig().isLinkPartial())
    Header->e_phoff = sizeof(ElfXX_Ehdr);
  else
    Header->e_phoff = 0x0;

  Header->e_shoff = getLastStartOffset<ELFT>();
  Header->e_flags = getModule().getBackend().getInfo().getELFFlags();
  Header->e_ehsize = sizeof(ElfXX_Ehdr);
  Header->e_phentsize = sizeof(ElfXX_Phdr);
  Header->e_phnum = getModule().getBackend().getELFSegmentTable().size();
  Header->e_shentsize = sizeof(ElfXX_Shdr);
  if (getModule().size() >= SHN_LORESERVE)
    Header->e_shnum = SHN_UNDEF;
  else
    Header->e_shnum = getModule().size();
  size_t Shstrndx = getModule().getSection(".shstrtab")->getIndex();
  if (Shstrndx >= SHN_LORESERVE)
    Header->e_shstrndx = SHN_XINDEX;
  else
    Header->e_shstrndx = Shstrndx;
}

/// getEntryPoint
uint64_t ELFObjectWriter::getEntryPoint() const {
  llvm::StringRef EntryName = getModule().getBackend().getEntry();
  uint64_t Result = 0x0;

  bool IssueWarning =
      (getConfig().getOptions().hasEntry() && !getConfig().isLinkPartial() &&
       !getConfig().isSharedLibraryOrPIE());

  if (string::isValidCIdentifier(EntryName)) {
    const LDSymbol *EntrySymbol =
        getModule().getNamePool().findSymbol(EntryName.str());
    if (EntrySymbol &&
        (EntrySymbol->getDesc() != ResolveInfo::Define && IssueWarning)) {
      getConfig().raise(Diag::warn_entry_symbol_not_found) << EntryName << 0;
      return (Result = 0);
    }
    if (!EntrySymbol)
      return (Result = 0);
    Result = EntrySymbol->getValue();
  } else {
    if (EntryName.getAsInteger(0, Result)) {
      getConfig().raise(Diag::warn_entry_symbol_bad_value) << EntryName << 0;
      return Result = 0;
    }
  }
  return Result;
}

// emitSectionHeader - emit ElfXX_Shdr
template <typename ELFT>
void ELFObjectWriter::emitSectionHeader(
    llvm::FileOutputBuffer &CurOutput) const {
  typedef typename ELFT::Shdr ElfXX_Shdr;

  // emit section header
  unsigned int SectNum = getModule().size();
  unsigned int HeaderSize = sizeof(ElfXX_Shdr) * SectNum;
  MemoryRegion Region = getModule().getBackend().getFileOutputRegion(
      CurOutput, getLastStartOffset<ELFT>(), HeaderSize);
  ElfXX_Shdr *Shdr = (ElfXX_Shdr *)Region.begin();

  unsigned int SectIdx = 0;
  unsigned int Shstridx = 0; // nullptr section has empty name
  for (; SectIdx < SectNum; ++SectIdx) {
    ELFSection *LdSect = getModule().getSectionTable().at(SectIdx);
    Shdr[SectIdx].sh_name = Shstridx;
    Shdr[SectIdx].sh_type = LdSect->getType();
    Shdr[SectIdx].sh_flags = LdSect->getFlags();
    Shdr[SectIdx].sh_addr = LdSect->getAddr();
    Shdr[SectIdx].sh_offset = LdSect->getOffset();
    if (SectIdx == 0 && getModule().size() >= SHN_LORESERVE)
      Shdr[SectIdx].sh_size = getModule().size();
    else
      Shdr[SectIdx].sh_size = LdSect->getSize();
    Shdr[SectIdx].sh_addralign = LdSect->getAddrAlign();
    Shdr[SectIdx].sh_entsize = getSectEntrySize<ELFT>(*LdSect);
    if (SectIdx == 0 &&
        getModule().getSection(".shstrtab")->getIndex() >= SHN_LORESERVE)
      Shdr[SectIdx].sh_link = getModule().getSection(".shstrtab")->getIndex();
    else
      Shdr[SectIdx].sh_link = getSectLink(*LdSect);
    Shdr[SectIdx].sh_info = getSectInfo(*LdSect);

    // adjust strshidx
    Shstridx += LdSect->getName().size() + 1;
  }
}

// emitProgramHeader - emit ElfXX_Phdr
template <typename ELFT>
void ELFObjectWriter::emitProgramHeader(llvm::FileOutputBuffer &Output) const {
  using ProgramHeader = typename ELFT::Phdr;
  constexpr uint64_t StartOffset = sizeof(typename ELFT::Ehdr);
  constexpr uint64_t EntrySize = sizeof(ProgramHeader);
  auto &Backend = getModule().getBackend();
  auto &Segments = Backend.getELFSegmentTable();
  // Program header must start directly after ELF header
  MemoryRegion Region = Backend.getFileOutputRegion(
      Output, StartOffset, Segments.size() * EntrySize);
  auto *Headers = reinterpret_cast<ProgramHeader *>(Region.begin());

  // Iterate the elf segment table in GNULDBackend
  size_t Index = 0;
  for (const ELFSegment *Segment : Segments.getSegmentRange()) {
    ProgramHeader &Header = Headers[Index++];
    Header.p_type = Segment->getType();
    Header.p_flags = Segment->getFlag();
    Header.p_offset = Segment->getOffset();
    Header.p_vaddr = Segment->getVaddr();
    Header.p_paddr = Segment->getPaddr();
    Header.p_filesz = Segment->getFilesz();
    Header.p_memsz = Segment->getMemsz();
    Header.p_align = Segment->getAlign();
  }
}

/// emitShStrTab - emit section string table
void ELFObjectWriter::emitShStrTab(ELFSection *StringTable,
                                   llvm::FileOutputBuffer &Output) {
  // write out data
  MemoryRegion Region = getModule().getBackend().getFileOutputRegion(
      Output, StringTable->getOffset(), StringTable->getSize());
  char *Data = reinterpret_cast<char *>(Region.begin());
  size_t StringTableOffset = 0;
  for (const ELFSection *Section : getModule()) {
    strcpy(Data + StringTableOffset, Section->getName().data());
    StringTableOffset += Section->getName().size() + 1;
  }
}

/// emitRelocation
template <typename ELFT>
void ELFObjectWriter::emitRelocation(ELFSection *CurSection,
                                     MemoryRegion &CurRegion,
                                     bool isDyn) const {
  if (CurSection->getType() == SHT_REL) {
    emitRel<ELFT>(CurSection, CurRegion, isDyn);
  }
  if (CurSection->getType() == SHT_RELA) {
    emitRela<ELFT>(CurSection, CurRegion, isDyn);
  }
}

// emitRel - emit ElfXX_Rel
template <typename ELFT>
void ELFObjectWriter::emitRel(ELFSection *CurSection, MemoryRegion &CurRegion,
                              bool isDyn) const {
  typedef typename ELFT::Rel ElfXX_Rel;
  typedef typename ELFT::Addr ElfXX_Addr;
  typedef typename ELFT::Word ElfXX_Word;

  ElfXX_Rel *Rel = reinterpret_cast<ElfXX_Rel *>(CurRegion.begin());

  FragmentRef *FragRef = nullptr;

  for (auto &R : CurSection->getRelocations()) {
    ElfXX_Addr ROffset = (ElfXX_Addr)0;
    ElfXX_Word RSym = (ElfXX_Word)0;
    FragRef = R->getTargetRef();

    if ((isDyn || !getConfig().getOptions().getEmitRelocs() ||
         getConfig().getOptions().getEmitGNUCompatRelocs()) &&
        (getConfig().isSharedLibraryOrPIE() ||
         getConfig().isNonPIEExecutable())) {
      ROffset = static_cast<ElfXX_Addr>(
          FragRef->getOutputELFSection()->getAddr() +
          FragRef->getOutputOffset(getModule(), getConfig()));
    } else {
      ROffset = static_cast<ElfXX_Addr>(
          FragRef->getOutputOffset(getModule(), getConfig()));
    }

    if (!isDyn) {
      if (R->getSymInfo()) {
        RSym = static_cast<ElfXX_Word>(getModule().getBackend().getSymbolIdx(
            R->getSymInfo()->getOutputSymbol(), true));
        if (shouldEmitReloc(*R)) {
          emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset);
          ++Rel;
        }
      }
      continue;
    }

    GNULDBackend::DynRelocType DynRelocType =
        getModule().getBackend().getDynRelocType(R);

    switch (DynRelocType) {
    case GNULDBackend::DynRelocType::DEFAULT:
    case GNULDBackend::DynRelocType::JMP_SLOT:
    case GNULDBackend::DynRelocType::GLOB_DAT:
    case GNULDBackend::DynRelocType::TPREL_GLOBAL:
    case GNULDBackend::DynRelocType::WORD_DEPOSIT: {
      RSym = static_cast<ElfXX_Word>(getModule().getBackend().getDynSymbolIdx(
          R->getSymInfo()->getOutputSymbol()));

      emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset);
      break;
    }
    case GNULDBackend::DynRelocType::RELATIVE:
      emitRelocation<ELFT>(*Rel, R->getType(), 0, ROffset);
      break;
    case GNULDBackend::DynRelocType::TLSDESC_GLOBAL:
    case GNULDBackend::DynRelocType::TLSDESC_LOCAL:
      break;
    case GNULDBackend::DynRelocType::DTPMOD_GLOBAL:
    case GNULDBackend::DynRelocType::DTPREL_GLOBAL: {
      if (R->getSymInfo())
        RSym = static_cast<ElfXX_Word>(getModule().getBackend().getDynSymbolIdx(
            R->getSymInfo()->getOutputSymbol()));

      emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset);
      break;
    }
    case GNULDBackend::DynRelocType::DTPMOD_LOCAL:
    case GNULDBackend::DynRelocType::DTPREL_LOCAL:
      emitRelocation<ELFT>(*Rel, R->getType(), 0, ROffset);
      break;

    case GNULDBackend::DynRelocType::TPREL_LOCAL:
      emitRelocation<ELFT>(*Rel, R->getType(), 0, ROffset);
      break;
    }
    ++Rel;
  }
}

// emitRela - emit ElfXX_Rela
template <typename ELFT>
void ELFObjectWriter::emitRela(ELFSection *S, MemoryRegion &CurRegion,
                               bool isDyn) const {
  typedef typename ELFT::Rela ElfXX_Rela;
  typedef typename ELFT::Addr ElfXX_Addr;
  typedef typename ELFT::Word ElfXX_Word;

  ElfXX_Rela *Rel = reinterpret_cast<ElfXX_Rela *>(CurRegion.begin());

  FragmentRef *FragRef = nullptr;

  for (auto &R : S->getRelocations()) {
    ElfXX_Addr ROffset = (ElfXX_Addr)0;
    ElfXX_Word RSym = (ElfXX_Word)0;

    FragRef = R->getTargetRef();

    if ((isDyn || !getConfig().getOptions().getEmitRelocs() ||
         getConfig().getOptions().getEmitGNUCompatRelocs()) &&
        (getConfig().isSharedLibraryOrPIE() ||
         getConfig().isNonPIEExecutable())) {
      ROffset = static_cast<ElfXX_Addr>(
          FragRef->getOutputELFSection()->getAddr() +
          FragRef->getOutputOffset(getModule(), getConfig()));
    } else {
      ROffset = static_cast<ElfXX_Addr>(
          FragRef->getOutputOffset(getModule(), getConfig()));
    }

    auto RAddend = R->getAddend();
    if (!isDyn) {
      if (R->getSymInfo()) {
        // TODO: QTOOL-102747: relocations to discarded debug sections
        // should be removed when tombstones are inserted or replaced with
        // REL_NONE. In that case getSymbolIdx should never be expected to
        // look for an invalid symbol.
        RSym = static_cast<ElfXX_Word>(getModule().getBackend().getSymbolIdx(
            R->getSymInfo()->getOutputSymbol(), true));
        if (shouldEmitReloc(*R)) {
          emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset, RAddend);
          ++Rel;
        }
      }
      continue;
    }

    GNULDBackend::DynRelocType DynRelocType =
        getModule().getBackend().getDynRelocType(R);

    switch (DynRelocType) {
    case GNULDBackend::DynRelocType::DEFAULT:
    case GNULDBackend::DynRelocType::JMP_SLOT:
    case GNULDBackend::DynRelocType::GLOB_DAT:
    case GNULDBackend::DynRelocType::TPREL_GLOBAL:
    case GNULDBackend::DynRelocType::WORD_DEPOSIT: {
      RSym = static_cast<ElfXX_Word>(getModule().getBackend().getDynSymbolIdx(
          R->getSymInfo()->getOutputSymbol()));

      emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset, RAddend);
      break;
    }
    case GNULDBackend::DynRelocType::RELATIVE: {
      emitRelocation<ELFT>(
          *Rel, R->getType(), 0, ROffset,
          getModule().getBackend().getRelocator()->getSymValue(R) + RAddend);
      // llvm::errs() << "Writer Name : " << R->symInfo()->name() << " Addend :
      // " << r_addend << "\n";
    } break;

    case GNULDBackend::DynRelocType::TLSDESC_GLOBAL:
    case GNULDBackend::DynRelocType::DTPMOD_GLOBAL:
    case GNULDBackend::DynRelocType::DTPREL_GLOBAL: {
      if (R->getSymInfo())
        RSym = static_cast<ElfXX_Word>(getModule().getBackend().getDynSymbolIdx(
            R->getSymInfo()->getOutputSymbol()));
      emitRelocation<ELFT>(*Rel, R->getType(), RSym, ROffset, RAddend);
      break;
    }
    case GNULDBackend::DynRelocType::DTPMOD_LOCAL:
    case GNULDBackend::DynRelocType::DTPREL_LOCAL:
      emitRelocation<ELFT>(*Rel, R->getType(), 0, ROffset, 0);
      break;

    case GNULDBackend::DynRelocType::TLSDESC_LOCAL:
    case GNULDBackend::DynRelocType::TPREL_LOCAL:
      emitRelocation<ELFT>(
          *Rel, R->getType(), 0, ROffset,
          getModule().getBackend().getRelocator()->getSymValue(R) + RAddend);
      break;
    }
    ++Rel;
  }
}

/// getSectEntrySize - compute ElfXX_Shdr::sh_entsize
template <typename ELFT>
uint64_t ELFObjectWriter::getSectEntrySize(const ELFSection &section) const {
  typedef typename ELFT::Word ElfXX_Word;
  typedef typename ELFT::Sym ElfXX_Sym;
  typedef typename ELFT::Rel ElfXX_Rel;
  typedef typename ELFT::Rela ElfXX_Rela;
  typedef typename ELFT::Dyn ElfXX_Dyn;

  if (section.isGroupKind())
    return sizeof(llvm::ELF::Elf32_Word);
  if (llvm::ELF::SHT_DYNSYM == section.getType() ||
      llvm::ELF::SHT_SYMTAB == section.getType())
    return sizeof(ElfXX_Sym);
  if (section.isRel())
    return sizeof(ElfXX_Rel);
  if (section.isRela())
    return sizeof(ElfXX_Rela);
  if (llvm::ELF::SHT_HASH == section.getType() ||
      llvm::ELF::SHT_GNU_HASH == section.getType() ||
      llvm::ELF::SHT_SYMTAB_SHNDX == section.getType())
    return sizeof(ElfXX_Word);
  if (llvm::ELF::SHT_DYNAMIC == section.getType())
    return sizeof(ElfXX_Dyn);
  // FIXME: We should get the entsize from input since the size of each
  // character is specified in the section header's sh_entsize field.
  // For example, traditional string is 0x1, UCS-2 is 0x2, ... and so on.
  // Ref: http://www.sco.com/developers/gabi/2003-12-17/ch4.sheader.html
  if (section.getFlags() & llvm::ELF::SHF_STRINGS)
    return section.getEntSize();
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (section.getType() == llvm::ELF::SHT_GNU_versym)
    return section.getEntSize();
  if (section.getType() == llvm::ELF::SHT_GNU_verdef)
    return section.getEntSize();
  if (section.getType() == llvm::ELF::SHT_GNU_verneed)
    return section.getEntSize();
#endif
  return 0x0;
}

/// getSectLink - compute ElfXX_Shdr::sh_link
uint64_t ELFObjectWriter::getSectLink(const ELFSection &Section) const {
  ELFSection *Link = nullptr;
  if (Section.isGroupKind())
    Link = getModule().getBackend().getSymTab();
  if (llvm::ELF::SHT_SYMTAB == Section.getType())
    Link = getModule().getBackend().getStrTab();
  if (llvm::ELF::SHT_SYMTAB_SHNDX == Section.getType())
    Link = getModule().getBackend().getSymTab();
  if (llvm::ELF::SHT_DYNSYM == Section.getType())
    Link = getModule().getBackend().getDynStrSection();
  if (llvm::ELF::SHT_DYNAMIC == Section.getType())
    Link = getModule().getBackend().getDynStrSection();
  if (llvm::ELF::SHT_HASH == Section.getType() ||
      llvm::ELF::SHT_GNU_HASH == Section.getType())
    Link = getModule().getBackend().getDynSymSection();
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (llvm::ELF::SHT_GNU_versym == Section.getType())
    Link = getModule().getBackend().getDynSymSection();
  if (llvm::ELF::SHT_GNU_verdef == Section.getType())
    Link = getModule().getBackend().getDynStrSection();
  if (llvm::ELF::SHT_GNU_verneed == Section.getType())
    Link = getModule().getBackend().getDynStrSection();
#endif
  if (getConfig().isLinkPartial() &&
      llvm::ELF::SHF_LINK_ORDER & Section.getFlags() && Section.getLink())
    return Section.getLink()->getOutputSection()->getSection()->getIndex();
  if (Section.isRelocationSection()) {
    if (Section.getKind() != LinkerSectionKind::DynamicRelocation)
      Link = getModule().getBackend().getSymTab();
    else
      Link = getModule().getBackend().getDynSymSection();
  }
  if (!Link)
    return getModule().getBackend().getSectLink(&Section);

  if (Link->isIgnore() || Link->isDiscard())
    return 0;
  // For internal (input) sections, return the output section index.
  if (ELFSection *OutSect = Link->getOutputELFSection())
    return OutSect->getIndex();
  return Link->getIndex();
}

/// getSectInfo - compute ElfXX_Shdr::sh_info
uint64_t ELFObjectWriter::getSectInfo(const ELFSection &Section) const {
  if (Section.isGroupKind())
    return getModule().getBackend().getSymbolIdx(Section.getSignatureSymbol());

  if (llvm::ELF::SHT_SYMTAB == Section.getType() ||
      llvm::ELF::SHT_DYNSYM == Section.getType())
    return Section.getInfo();

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (llvm::ELF::SHT_GNU_verdef == Section.getType()) {
    return getModule().getBackend().getGNUVerDefFragment()->getDefCount();
  }
  if (llvm::ELF::SHT_GNU_verneed == Section.getType())
    return getModule().getBackend().getGNUVerNeedFragment()->getNeedCount();
#endif

  if (Section.isRelocationSection()) {
    auto *InfoLink = llvm::dyn_cast_or_null<ELFSection>(Section.getLink());
    if (nullptr != InfoLink) {
      uint32_t Idx = getModule().getBackend().getSectionIdx(InfoLink);
      if (Idx != UINT32_MAX)
        return Idx;
      Idx = getModule().getBackend().getSectionIdx(
          InfoLink->getOutputELFSection());
      ASSERT(Idx != UINT32_MAX,
             "Relocation section " + Section.getName().str() + "is not linked");
      if (Idx != UINT32_MAX)
        return Idx;
    }
  }

  return 0x0;
}

/// getLastStartOffset
template <typename ELFT> uint64_t ELFObjectWriter::getLastStartOffset() const {
  const ELFSection *lastSect = getModule().back();
  assert(lastSect != nullptr);
  if (ELFT::Is64Bits)
    return llvm::alignTo<64>(lastSect->getOffset() + lastSect->getSize());
  return llvm::alignTo<32>(lastSect->getOffset() + lastSect->getSize());
}

/// emitGroupData
void ELFObjectWriter::emitGroup(ELFSection *S, MemoryRegion &CurRegion) {
  size_t CurOffset = 0;
  for (auto &Frag : S->getFragmentList()) {
    if (Frag->getKind() != Fragment::Region)
      continue;
    RegionFragment &RegionFrag = llvm::cast<RegionFragment>(*Frag);
    const uint8_t *From = (const uint8_t *)RegionFrag.getRegion().data();
    size_t GroupDataSize =
        RegionFrag.getRegion().size() / sizeof(llvm::ELF::Elf32_Word);
    // copy the contents
    memcpy(CurRegion.begin() + CurOffset, From, Frag->getSize());
    uint8_t *GroupData = (uint8_t *)(CurRegion.begin() + CurOffset);
    auto *Si = S->getGroupSections().begin();
    auto *Se = S->getGroupSections().end();
    for (size_t Index = 1; Index < GroupDataSize; ++Index) {
      if (Si == Se)
        break;
      uint32_t SectionIdx = (*Si)->getOutputELFSection()->getIndex();
      std::memcpy(GroupData + (Index * sizeof(llvm::ELF::Elf32_Word)),
                  &SectionIdx, sizeof(llvm::ELF::Elf32_Word));
      ++Si;
    }
    CurOffset += Frag->getSize();
  }
}

eld::Expected<void> ELFObjectWriter::emitSection(ELFSection *Section,
                                                 MemoryRegion &Region) const {
  for (auto *SectionFragment : Section->getFragmentList()) {
    eld::Expected<void> EmitResult =
        SectionFragment->emit(Region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(EmitResult);
  }
  return {};
}

bool ELFObjectWriter::shouldEmitReloc(const Relocation &Reloc) const {
  const ResolveInfo *RI = Reloc.getSymInfo();
  if (RI == ResolveInfo::null())
    return true;
  return getModule().getBackend().getSymbolIdx(RI->getOutputSymbol(),
                                               /*IgnoreUnknown=*/true);
}

/// emitRelocation - write data to the ELFX_Rel entry
/// Please note that it is okay to use 64-bit types for
/// ELFX_Rel because 64-bit signed type can represent
/// all the values of 32-bit signed type and the conversion
/// between 32-bit and 64-bit is well-defined as long as the
/// value fits in the 32-bit signed range. Similar reasoning
/// is also valid for the conversion between 32-bit and 64-bit
/// unsigned values.
template <typename ELFT>
void ELFObjectWriter::emitRelocation(typename ELFT::Rel &Entry,
                                     Relocation::Type Type,
                                     uint32_t SymbolIndex,
                                     uint64_t Offset) const {
  Entry.r_offset = Offset;
  Entry.setSymbolAndType(SymbolIndex, Type, false);
}

/// emitRelocation - write data to the ELFX_Rela entry
template <typename ELFT>
void ELFObjectWriter::emitRelocation(typename ELFT::Rela &Entry,
                                     Relocation::Type Type,
                                     uint32_t SymbolIndex, uint64_t Offset,
                                     int64_t Addend) const {
  Entry.r_offset = Offset;
  Entry.r_addend = Addend;
  Entry.setSymbolAndType(SymbolIndex, Type, false);
}

template uint64_t ELFObjectWriter::getOutputSize<llvm::object::ELF32LE>() const;
template uint64_t ELFObjectWriter::getOutputSize<llvm::object::ELF64LE>() const;
template void ELFObjectWriter::writeELFHeader<llvm::object::ELF32LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::writeELFHeader<llvm::object::ELF64LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::emitSectionHeader<llvm::object::ELF32LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::emitSectionHeader<llvm::object::ELF64LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::emitProgramHeader<llvm::object::ELF32LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::emitProgramHeader<llvm::object::ELF64LE>(
    llvm::FileOutputBuffer &CurOutput) const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF32LE>(
    ELFSection *CurSection, MemoryRegion &CurRegion, bool isDyn) const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF64LE>(
    ELFSection *CurSection, MemoryRegion &CurRegion, bool isDyn) const;
template void ELFObjectWriter::emitRel<llvm::object::ELF32LE>(
    ELFSection *CurSection, MemoryRegion &CurRegion, bool isDyn) const;
template void ELFObjectWriter::emitRela<llvm::object::ELF64LE>(
    ELFSection *CurSection, MemoryRegion &CurRegion, bool isDyn) const;
template uint64_t ELFObjectWriter::getSectEntrySize<llvm::object::ELF32LE>(
    const ELFSection &section) const;
template uint64_t ELFObjectWriter::getSectEntrySize<llvm::object::ELF64LE>(
    const ELFSection &section) const;
template uint64_t
ELFObjectWriter::getLastStartOffset<llvm::object::ELF32LE>() const;
template uint64_t
ELFObjectWriter::getLastStartOffset<llvm::object::ELF64LE>() const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF32LE>(
    llvm::object::ELF32LE::Rel &, Relocation::Type, uint32_t, uint64_t) const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF64LE>(
    llvm::object::ELF64LE::Rel &, Relocation::Type, uint32_t, uint64_t) const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF32LE>(
    llvm::object::ELF32LE::Rela &, Relocation::Type, uint32_t, uint64_t,
    int64_t) const;
template void ELFObjectWriter::emitRelocation<llvm::object::ELF64LE>(
    llvm::object::ELF64LE::Rela &, Relocation::Type, uint32_t, uint64_t,
    int64_t) const;
