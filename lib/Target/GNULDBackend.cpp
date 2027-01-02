//===- GNULDBackend.cpp----------------------------------------------------===//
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
#include "eld/Target/GNULDBackend.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/BranchIsland/StubFactory.h"
#include "eld/Config/Config.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Config/Version.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Diagnostics/DiagnosticInfos.h"
#include "eld/Fragment/BuildIDFragment.h"
#include "eld/Fragment/DynStrFragment.h"
#include "eld/Fragment/DynSymFragment.h"
#include "eld/Fragment/DynamicFragment.h"
#include "eld/Fragment/EhFrameFragment.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/GNUHashFragment.h"
#include "eld/Fragment/GOT.h"
#include "eld/Fragment/MergeDataFragment.h"
#include "eld/Script/OverlayDesc.h"
#include "llvm/ADT/StringSet.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Fragment/GNUVerDefFragment.h"
#include "eld/Fragment/GNUVerNeedFragment.h"
#include "eld/Fragment/GNUVerSymFragment.h"
#endif
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Fragment/SFrameFragment.h"
#include "eld/Fragment/StringFragment.h"
#include "eld/Fragment/SysVHashFragment.h"
#include "eld/Fragment/TimingFragment.h"
#include "eld/Input/ELFDynObjectFile.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/InputTree.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/LayoutMap/TextLayoutPrinter.h"
#include "eld/LayoutMap/YamlLayoutPrinter.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Object/ScriptMemoryRegion.h"
#include "eld/Object/SectionMap.h"
#include "eld/PluginAPI/ControlFileSizePlugin.h"
#include "eld/PluginAPI/ControlMemorySizePlugin.h"
#include "eld/PluginAPI/PluginADT.h"
#include "eld/PluginAPI/PluginBase.h"
#include "eld/Readers/ArchiveParser.h"
#include "eld/Readers/BinaryFileParser.h"
#include "eld/Readers/BitcodeReader.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Readers/ELFDynObjParser.h"
#include "eld/Readers/ELFExecObjParser.h"
#include "eld/Readers/ELFRelocObjParser.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/EhFrameHdrSection.h"
#include "eld/Script/MemoryCmd.h"
#include "eld/Script/OutputSectDesc.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/StringList.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Script/VersionScript.h"
#endif
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Script/ScopedScriptEvalContext.h"
#include "eld/Support/DynamicLibrary.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/Support/Utils.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/Relocator.h"
#include "eld/Target/TargetInfo.h"
#include "eld/Writers/SymDefWriter.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/BinaryStreamWriter.h"
#include "llvm/Support/FileOutputBuffer.h"
#include "llvm/Support/Memory.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace {
uint64_t alignToELFSpec(uint64_t Vma, uint64_t Offset, uint64_t SegAlign) {
  // Align according to ELF spec.
  if ((Vma & (SegAlign - 1)) != (Offset & (SegAlign - 1))) {
    int64_t padding = (Vma & (SegAlign - 1)) - (Offset & (SegAlign - 1));
    if (padding < 0)
      padding = SegAlign + padding;
    Offset += padding;
  }
  return Offset;
}

} // anonymous namespace
using namespace eld;

//===----------------------------------------------------------------------===//
// GNULDBackend
//===----------------------------------------------------------------------===//
GNULDBackend::GNULDBackend(LinkerConfig &Config, Module &LinkModule,
                           TargetInfo *Info)
    : LinkConfig(Config), LinkModule(LinkModule), TargetDetails(Info),
      ProgramSegments(make<ELFSegmentFactory>()),
      IsSectionTracingRequested(
          Config.getOptions().isSectionTracingRequested()) {}

GNULDBackend::~GNULDBackend() {}

uint64_t GNULDBackend::getDefaultTombstoneValue(const Relocation *R) const {
  llvm::StringRef SectionName =
      R->getTargetRef()->getFragment()->getOwningSection()->getName();
  // Legacy range and location lists reserve (0,0) for the end of the list.
  if (SectionName == ".debug_loc" || SectionName == ".debug_ranges")
    return 1;
  return 0;
}

size_t GNULDBackend::sectionStartOffset() const {
  if (getConfig().isBinaryOutput())
    return 0x0;

  switch (getConfig().getTargetOptions().getBitClass()) {
  case 32u:
    return sizeof(llvm::ELF::Elf32_Ehdr) +
           (getELFSegmentTable().size() + getNumReservedSegments()) *
               sizeof(llvm::ELF::Elf32_Phdr);
  case 64u:
    return sizeof(llvm::ELF::Elf64_Ehdr) +
           (getELFSegmentTable().size() + getNumReservedSegments()) *
               sizeof(llvm::ELF::Elf64_Phdr);
  default:
    getConfig().raise(Diag::unsupported_bitclass)
        << getConfig().getTargetOptions().getTriple().str()
        << getConfig().getTargetOptions().getBitClass();
    return 0;
  }
}

bool GNULDBackend::handleOrphanSection(const ELFSection *Elem) const {
  if (!Elem->getSize())
    return false;
  if (getConfig().getOptions().getOrphanMode() ==
      GeneralOptions::OrphanMode::Error) {
    getConfig().raise(Diag::err_found_orphan_section)
        << Elem->getDecoratedName(getConfig().getOptions());
    return true;
  } else if (getConfig().getOptions().getOrphanMode() ==
             GeneralOptions::OrphanMode::Warn) {
    getConfig().raise(Diag::warn_found_orphan_section)
        << Elem->getDecoratedName(getConfig().getOptions());
  }
  return false;
}

bool GNULDBackend::isSymbolStringTableSection(const ELFSection *Elem) const {
  if (Elem->getType() == llvm::ELF::SHT_SYMTAB ||
      Elem->getType() == llvm::ELF::SHT_STRTAB)
    return true;
  return false;
}

bool GNULDBackend::isNonDymSymbolStringTableSection(
    const ELFSection *Elem) const {
  if (isSymbolStringTableSection(Elem) && !(Elem->isAlloc()))
    return true;
  return false;
}

uint64_t GNULDBackend::getSectLink(const ELFSection *S) const {
  auto *O = S->getOutputSection();
  if (PluginLinkedSections.contains(O))
    return S->getLink()->getIndex();
  return llvm::ELF::SHN_UNDEF;
}

bool GNULDBackend::shouldskipAssert(const Assignment *Assign) const {
  return (!Assign->hasDot() && Assign->getType() == Assignment::ASSERT);
}

LinkerConfig &GNULDBackend::getConfig() const { return LinkConfig; }

void GNULDBackend::insertTimingFragmentStub() {
  llvm::StringRef ModuleName =
      Saver.save(getConfig().getOptions().outputFileName());
  auto *Fragment = make<TimingFragment>(0, 0, ModuleName, OutputTimingSection);
  OutputTimingSection->addFragmentAndUpdateSize(Fragment);
  if (LayoutInfo *Layout = getModule().getLayoutInfo())
    Layout->recordFragment(Fragment->getOwningSection()->getInputFile(),
                           Fragment->getOwningSection(), Fragment);
  OutputTimingFragment = Fragment;
}

llvm::StringRef GNULDBackend::getSectionTypeName(uint32_t Type) const {
  return llvm::object::getELFSectionTypeName(getInfo().machine(), Type);
}

eld::Expected<void> GNULDBackend::initStdSections() {
  eld::RegisterTimer T("Initialize ELF default sections", "Link Summary",
                       getConfig().getOptions().printTimingStats());

  // Create standard ELF sections
  ELFSection *NullSection = createOutputSection("", LinkerSectionKind::Null,
                                                llvm::ELF::SHT_NULL, 0x0, 0x0);
  NullSection->setOffset(0);

  SectionNameTable =
      createOutputSection(".shstrtab", LinkerSectionKind::NamePool,
                          llvm::ELF::SHT_STRTAB, 0x0, 0x1);

  SymbolTableSection = createOutputSection(
      ".symtab", LinkerSectionKind::NamePool, llvm::ELF::SHT_SYMTAB, 0x0,
      getConfig().getTargetOptions().getBitClass() / 8);

  SymbolTableIndexSection =
      createOutputSection(".symtab_shndxr", LinkerSectionKind::NamePool,
                          llvm::ELF::SHT_SYMTAB_SHNDX, 0x0, 4);

  StringTableSection = createOutputSection(
      ".strtab", LinkerSectionKind::NamePool, llvm::ELF::SHT_STRTAB, 0x0, 0x1);

  if (!getConfig().isStaticLink() || getConfig().getOptions().isPIE() ||
      getConfig().getOptions().getForceDynamic()) {
    ELFSection *DynSymSection = LinkModule.createInternalSection(
        Module::InternalInputType::DynamicSections, LinkerSectionKind::Internal,
        ".dynsym", llvm::ELF::SHT_DYNSYM, llvm::ELF::SHF_ALLOC,
        getConfig().getTargetOptions().getBitClass() / 8);
    DynamicSymbolFragment =
        make<DynSymFragment>(DynSymSection, DynamicSymbols,
                             getConfig().getTargetOptions().is32Bits(),
                             getConfig().getTargetOptions().getBitClass() / 8);
    DynSymSection->addFragmentAndUpdateSize(DynamicSymbolFragment);
    DynamicSymbolSection = DynSymSection;

    ELFSection *DynStrSection = LinkModule.createInternalSection(
        Module::InternalInputType::DynamicSections, LinkerSectionKind::Internal,
        ".dynstr", llvm::ELF::SHT_STRTAB, llvm::ELF::SHF_ALLOC, 1);
    DynamicStrings = make<DynStrFragment>(DynStrSection);
    DynStrSection->addFragmentAndUpdateSize(DynamicStrings);
    DynamicStringSection = DynStrSection;

    ELFSection *DynSection = LinkModule.createInternalSection(
        Module::InternalInputType::DynamicSections, LinkerSectionKind::Internal,
        ".dynamic", llvm::ELF::SHT_DYNAMIC,
        llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
        getConfig().getTargetOptions().getBitClass() / 8);
    DynamicTable = make<ELFDynamic>(getConfig(), *DynSection);
    DynamicSectionFragment =
        make<DynamicFragment>(DynSection, *DynamicTable,
                              getConfig().getTargetOptions().getBitClass() / 8);
    DynSection->addFragment(DynamicSectionFragment);
    DynamicSection = DynSection;
  }

  ELFSection *Interp = nullptr;

  if (getConfig().getOptions().getInsertTimingStats()) {
    OutputTimingSection = LinkModule.createInternalSection(
        Module::InternalInputType::Timing, LinkerSectionKind::Timing,
        ".note.qc.timing", llvm::ELF::SHT_NOTE, 0, 1);

    insertTimingFragmentStub();
  }

  // Interp section.
  if (!getConfig().isStaticLink() || getConfig().getOptions().isPIE() ||
      getConfig().getOptions().getForceDynamic()) {
    if (!getConfig().isSharedLibraryOrPIE() ||
        (getConfig().getOptions().isPIE())) {

      if (getConfig().getOptions().hasDynamicLinker()) {
        Interp = LinkModule.createInternalSection(
            Module::InternalInputType::DynamicSections, LinkerSectionKind::Note,
            ".interp", llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC, 1);
      }
    }
    if ((GeneralOptions::SystemV == getConfig().getOptions().getHashStyle() ||
         (GeneralOptions::Both == getConfig().getOptions().getHashStyle()))) {
      SysVHash = LinkModule.createInternalSection(
          Module::InternalInputType::DynamicSections,
          LinkerSectionKind::Regular, ".hash", llvm::ELF::SHT_HASH,
          llvm::ELF::SHF_ALLOC, 4);
    }
    if ((GeneralOptions::GNU == getConfig().getOptions().getHashStyle() ||
         (GeneralOptions::Both == getConfig().getOptions().getHashStyle()))) {
      GNUHash = LinkModule.createInternalSection(
          Module::InternalInputType::DynamicSections,
          LinkerSectionKind::Regular, ".gnu.hash", llvm::ELF::SHT_GNU_HASH,
          llvm::ELF::SHF_ALLOC, 4);
    }
  }

  // Create a .comment section.
  if (!getConfig().isLinkPartial()) {
    if (getConfig().getOptions().hasEhFrameHdr()) {
      EhFrameHeaderSection = LinkModule.createEhFrameHdrSection(
          Module::InternalInputType::EhFrameHdr, ".eh_frame_hdr",
          llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC,
          getConfig().getTargetOptions().is32Bits() ? 4 : 8);
    }
    EhFrameFillerSection = LinkModule.createInternalSection(
        Module::InternalInputType::EhFrameFiller, LinkerSectionKind::Regular,
        ".eh_frame", llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC, 4);
  }

  // Create .sframe output section if --sframe-hdr is set.
  if (getConfig().getOptions().hasSFrameHdr()) {
    SFrameOutputSection = LinkModule.createInternalSection(
        Module::InternalInputType::SFrameHdr, LinkerSectionKind::SFrame,
        ".sframe", llvm::ELF::SHT_GNU_SFRAME, llvm::ELF::SHF_ALLOC,
        getConfig().getTargetOptions().is32Bits() ? 4 : 8);
  }

  CommentSection = LinkModule.createInternalSection(
      Module::InternalInputType::LinkerVersion, LinkerSectionKind::Regular,
      ".comment", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_MERGE | llvm::ELF::SHF_STRINGS, 1, 1);
  makeVersionString();

  if (getConfig().getOptions().isBuildIDEnabled()) {
    BuildIDSection = LinkModule.createInternalSection(
        Module::InternalInputType::GNUBuildID, LinkerSectionKind::Note,
        ".note.gnu.build-id", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC, 4);
    BuildIDNote = make<BuildIDFragment>(BuildIDSection);
    eld::Expected<void> E = BuildIDNote->setBuildIDStyle(getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
    BuildIDSection->addFragmentAndUpdateSize(BuildIDNote);
  }

  if (!Interp)
    return eld::Expected<void>();

  Fragment *F = nullptr;
  if (getConfig().getOptions().hasDyld())
    F = make<StringFragment>(getConfig().getOptions().getDyld(), Interp);
  else
    F = make<StringFragment>(TargetDetails->getDyld(), Interp);
  Interp->addFragmentAndUpdateSize(F);

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();

  if (LayoutInfo)
    LayoutInfo->recordFragment(F->getOwningSection()->getInputFile(),
                               F->getOwningSection(), F);

  return eld::Expected<void>();
}

ELFSection *GNULDBackend::createOutputSection(llvm::StringRef Name,
                                              LinkerSectionKind Kind,
                                              uint32_t Type, uint32_t Flags,
                                              uint32_t Alignment) {
  ELFSection *Section =
      LinkModule.createOutputSection(Name.str(), Kind, Type, Flags, Alignment);
  Section->setHasNoFragments();
  return Section;
}

/// initStandardSymbols - define and initialize standard symbols.
/// This function is called after section merging but before read relocations.
bool GNULDBackend::initStandardSymbols() {
  eld::RegisterTimer T("Define and Initialize Standard Symbols",
                       "Add Default Standard Symbols",
                       getConfig().getOptions().printTimingStats());
  if (getConfig().isLinkPartial() ||
      LinkModule.getScript().getLinkerScriptHasSectionsCommand())
    return true;

  auto MayDefineStandardSym = [&](llvm::StringRef Symbol) {
    ProvideStandardSymbols[Symbol] = nullptr;
  };

  auto InitStandardSym = [&](llvm::StringRef A, llvm::StringRef B,
                             ELFSection *O) {
    LDSymbol *SymA = nullptr;
    LDSymbol *SymB = nullptr;
    if (!A.empty()) {
      SymA = LinkModule.getNamePool().findSymbol(A.str());
      if (SymA && SymA->isDyn())
        SymA = nullptr;
      if (SymA) {
        SymA->getResolveInfo()->setDesc(ResolveInfo::Define);
        SymA->getResolveInfo()->setBinding(ResolveInfo::Absolute);
        SymA->setShouldIgnore(false);
      }
    }
    if (!B.empty()) {
      SymB = LinkModule.getNamePool().findSymbol(B.str());
      if (SymB && SymB->isDyn())
        SymB = nullptr;
      if (SymB) {
        SymB->getResolveInfo()->setDesc(ResolveInfo::Define);
        SymB->getResolveInfo()->setBinding(ResolveInfo::Absolute);
        SymB->setShouldIgnore(false);
      }
    }
  };

  InitStandardSym("__eh_frame_start", "__eh_frame_end",
                  LinkModule.getSection(".eh_frame"));
  InitStandardSym("__eh_frame_hdr_start", "__eh_frame_hdr_end",
                  LinkModule.getSection(".eh_frame_hdr"));
  InitStandardSym("__sframe_start", "__sframe_end",
                  LinkModule.getSection(".sframe"));
  InitStandardSym("__preinit_array_start", "__preinit_array_end",
                  LinkModule.getSection(".preinit_array"));
  InitStandardSym("__init_array_start", "__init_array_end",
                  LinkModule.getSection(".init_array"));
  InitStandardSym("__fini_array_start", "__fini_array_end",
                  LinkModule.getSection(".fini_array"));
  InitStandardSym("_DYNAMIC", "", LinkModule.getSection(".dynamic"));
  InitStandardSym("__executable_start", "", LinkModule.getSection(".text"));
  InitStandardSym("", "etext", LinkModule.getSection(".text"));
  InitStandardSym("", "_etext", LinkModule.getSection(".text"));
  InitStandardSym("", "__etext", LinkModule.getSection(".text"));
  InitStandardSym("", "edata", LinkModule.getSection(".data"));
  InitStandardSym("", "_edata", LinkModule.getSection(".data"));
  InitStandardSym("__bss_start", "end", LinkModule.getSection(".bss"));
  InitStandardSym("", "_end", LinkModule.getSection(".bss"));
  MayDefineStandardSym("__ehdr_start");
  MayDefineStandardSym("__dso_handle");

  // Define __rel[a]_iplt_start/__rel[a]_iplt_end (used by glibc to process
  // R_*_IRELATIVE entries in static executables) if they are referenced. This
  // must run before scanRelocations creates GOT entries for them, so that the
  // GOT slots are populated with the correct symbol values.
  if (getConfig().isStaticLink())
    defineIRelativeRange();
  return true;
}

void GNULDBackend::DefineStandardSymFromSegment(
    llvm::StringRef A, llvm::StringRef B, uint32_t IncludePermissions,
    uint32_t ExcludePermissions, int SymBAlign, bool IsBSS, bool IsBackWards,
    uint32_t SegType) {
  eld::RegisterTimer T("Define Standard Symbols from Segments",
                       "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  LDSymbol *SymA = nullptr;
  LDSymbol *SymB = nullptr;
  ELFSegment *Seg = nullptr;
  if (IsBackWards)
    Seg = getELFSegmentTable().findr(SegType, IncludePermissions,
                                     ExcludePermissions);
  else
    Seg = getELFSegmentTable().find(SegType, IncludePermissions,
                                    ExcludePermissions);
  if (!Seg)
    return;
  if (!A.empty()) {
    SymA = LinkModule.getNamePool().findSymbol(A.str());
    if (SymA && SymA->isDyn())
      SymA = nullptr;
    if (SymA) {
      SymA->getResolveInfo()->setBinding(ResolveInfo::Global);
      if (IsBSS)
        SymA->setValue(Seg->getVaddr() + Seg->getFilesz());
      else
        SymA->setValue(Seg->getVaddr());
    }
  }
  if (!B.empty()) {
    SymB = LinkModule.getNamePool().findSymbol(B.str());
    if (SymB && SymB->isDyn())
      SymB = nullptr;
    if (SymB) {
      SymB->getResolveInfo()->setBinding(ResolveInfo::Global);
      SymB->setValue(Seg->getVaddr() + Seg->getMemsz());
      if (SymBAlign)
        SymB->setValue((SymB->getValue() + SymBAlign - 1) & ~(SymBAlign - 1));
    }
  }
}

int64_t GNULDBackend::getPLTAddr(ResolveInfo *Info) const { return 0; }

bool GNULDBackend::finalizeStandardSymbols() {
  eld::RegisterTimer T("Finalize Standard Symbols", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  if (getConfig().isLinkPartial() ||
      LinkModule.getScript().getLinkerScriptHasSectionsCommand())
    return true;

  auto DefineStandardSym = [&](llvm::StringRef A, llvm::StringRef B,
                               ELFSection *O) {
    LDSymbol *SymA = nullptr;
    LDSymbol *SymB = nullptr;
    if (!A.empty()) {
      SymA = LinkModule.getNamePool().findSymbol(A.str());
      if (SymA && SymA->isDyn())
        SymA = nullptr;
      if (O && SymA) {
        SymA->getResolveInfo()->setBinding(ResolveInfo::Global);
        SymA->setValue(O->getAddr());
      }
    }
    if (!B.empty()) {
      SymB = LinkModule.getNamePool().findSymbol(B.str());
      if (SymB && SymB->isDyn())
        SymB = nullptr;
      if (O && SymB) {
        SymB->getResolveInfo()->setBinding(ResolveInfo::Global);
        SymB->setValue(O->getAddr() + O->getSize());
      }
    }
  };

  DefineStandardSym("__eh_frame_start", "__eh_frame_end",
                    LinkModule.getSection(".eh_frame"));
  DefineStandardSym("__eh_frame_hdr_start", "__eh_frame_hdr_end",
                    LinkModule.getSection(".eh_frame_hdr"));
  DefineStandardSym("__sframe_start", "__sframe_end",
                    LinkModule.getSection(".sframe"));
  DefineStandardSym("__preinit_array_start", "__preinit_array_end",
                    LinkModule.getSection(".preinit_array"));
  DefineStandardSym("__init_array_start", "__init_array_end",
                    LinkModule.getSection(".init_array"));
  DefineStandardSym("__fini_array_start", "__fini_array_end",
                    LinkModule.getSection(".fini_array"));
  DefineStandardSym("_DYNAMIC", "", LinkModule.getSection(".dynamic"));
  DefineStandardSymFromSegment("__executable_start", "", llvm::ELF::PF_X,
                               llvm::ELF::PF_W);
  DefineStandardSymFromSegment("", "etext", llvm::ELF::PF_X, llvm::ELF::PF_W);
  DefineStandardSymFromSegment("", "_etext", llvm::ELF::PF_X, llvm::ELF::PF_W);
  DefineStandardSymFromSegment("", "__etext", llvm::ELF::PF_X, llvm::ELF::PF_W);
  DefineStandardSymFromSegment("", "edata", llvm::ELF::PF_W, llvm::ELF::PF_X);
  DefineStandardSymFromSegment("", "_edata", llvm::ELF::PF_W, llvm::ELF::PF_X);
  DefineStandardSymFromSegment("__bss_start", "end", llvm::ELF::PF_W,
                               llvm::ELF::PF_X, 8, true, true);
  DefineStandardSymFromSegment("", "_end", llvm::ELF::PF_W, llvm::ELF::PF_X, 8,
                               true, true);
  finalizeIRelativeRange();
  return true;
}

bool GNULDBackend::isStandardSymbol(llvm::StringRef Symbol) const {
  return (ProvideStandardSymbols.find(Symbol) != ProvideStandardSymbols.end());
}

void GNULDBackend::setStandardSymbol(llvm::StringRef Symbol, ResolveInfo *R) {
  ASSERT(ProvideStandardSymbols[Symbol] == nullptr,
         "Setting standard symbol " + Symbol.str() + "again!");
  ProvideStandardSymbols[Symbol] = R;
}

ResolveInfo *GNULDBackend::getStandardSymbol(llvm::StringRef Symbol) {
  auto P = ProvideStandardSymbols.find(Symbol);
  if (P == ProvideStandardSymbols.end())
    return nullptr;
  return P->second;
}

llvm::StringRef
GNULDBackend::parseSectionMagicSymbol(llvm::StringRef SymbolName) {
  llvm::StringRef SectionName;
  if (SymbolName.starts_with("__start_")) {
    SectionName = SymbolName.drop_front(8);
  } else if (SymbolName.starts_with("__stop_")) {
    SectionName = SymbolName.drop_front(7);
  } else
    return {};
  if (!string::isValidCIdentifier(SectionName))
    return {};
  return SectionName;
}

bool GNULDBackend::isSectionMagicSymbol(llvm::StringRef SymbolName) {
  llvm::StringRef SectionName = parseSectionMagicSymbol(SymbolName);
  return !SectionName.empty();
}

void GNULDBackend::defineStandardAndSectionMagicSymbol(const ResolveInfo &R) {
  // all references to __start_SECTION and __stop_SECTION must be
  // defined if they are referred.
  assert(R.isUndef());
  llvm::StringRef SymbolName = R.getName();
  llvm::StringRef SectionName = parseSectionMagicSymbol(SymbolName);

  // isStandardSymbol does not need to be called in a critical section because
  // the map is prepopulated with NULL pointers for each standard symbol.
  if (SectionName.empty()) {
    if (isStandardSymbol(SymbolName)) {
      LDSymbol *magic_sym =
          LinkModule.getIRBuilder()
              ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                  LinkModule.getInternalInput(Module::Script), SymbolName.str(),
                  ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Global,
                  0x0,                 // size
                  0x0,                 // value
                  FragmentRef::null(), // FragRef
                  ResolveInfo::Default);
      if (magic_sym)
        magic_sym->setShouldIgnore(false);
      setStandardSymbol(SymbolName, magic_sym->getResolveInfo());
    }
    return;
  }

  // Sections that are zero sized may not be emitted in the output. Its
  // desirable to search the sections that were placed in the sectionMap to
  // make the start and stop symbols point to them appropriately. These
  // symbols that are added do have a fragment but the section is not in the
  // output as they are zero sized, making those symbols ABSOLUTE symbols.
  ELFSection *Section =
      LinkModule.getScript().getSectionMap().find(SectionName.str());
  if (Section != nullptr && Section->getOutputSection()->getFirstFrag()) {
    FragmentRef *magic_fragref = nullptr;
    Fragment *F = Section->getOutputSection()->getFirstFrag();
    if (SymbolName.starts_with("__start_"))
      magic_fragref = make<FragmentRef>(*F, 0x0);
    else
      magic_fragref = make<FragmentRef>(*F, Section->getSize());

    ResolveInfo Info;
    Info.override(*LinkModule.getNamePool().findInfo(SymbolName.str()));
    LDSymbol *magic_sym =
        LinkModule.getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                LinkModule.getInternalInput(Module::Script), SymbolName.str(),
                ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Global,
                0x0,           // size
                0x0,           // value
                magic_fragref, // FragRef
                ResolveInfo::Protected);
    if (magic_sym)
      magic_sym->setShouldIgnore(false);
    // all symbols are already finalized, hence define the symbols address
    if (magic_sym)
      magic_sym->setValue(Section->getAddr() + magic_fragref->getOutputOffset(
                                                   LinkModule, getConfig()));
  }
}

bool GNULDBackend::defineStandardAndSectionMagicSymbols() {
  for (auto &G : LinkModule.getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    if (R->isUndef())
      defineStandardAndSectionMagicSymbol(*R);
    // If the symbol is still undefined, check
    // if linker script/target can provide definition
    if (R->isUndef())
      canProvideSymbol(R);
  }
  return true;
}

void GNULDBackend::defineIRelativeRange() {
  // It is up to the linker script to define these symbols when a SECTIONS
  // command is present.
  if (LinkModule.getScript().getLinkerScriptHasSectionsCommand())
    return;

  if (IRelativeStart || IRelativeEnd)
    return;

  // The relocation section that holds R_*_IRELATIVE entries is `.rela.plt` on
  // RELA targets and `.rel.plt` on REL targets; the range symbols are named to
  // match.
  const bool IsRela =
      getRelocator()->getRelocSectionType() == llvm::ELF::SHT_RELA;
  llvm::StringRef StartName = IsRela ? "__rela_iplt_start" : "__rel_iplt_start";
  llvm::StringRef EndName = IsRela ? "__rela_iplt_end" : "__rel_iplt_end";

  IRelativeStart =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              LinkModule.getInternalInput(Module::Script), StartName.str(),
              ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Global,
              0,   // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (IRelativeStart) {
    IRelativeStart->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(StartName.str()))
      getConfig().raise(Diag::target_specific_symbol) << StartName;
  }

  IRelativeEnd =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              LinkModule.getInternalInput(Module::Script), EndName.str(),
              ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Global,
              0,   // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (IRelativeEnd) {
    IRelativeEnd->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(EndName.str()))
      getConfig().raise(Diag::target_specific_symbol) << EndName;
  }
}

void GNULDBackend::finalizeIRelativeRange() {
  if (IRelativeStart && IRelativeEnd && getRelaPLT() &&
      getRelaPLT()->getOutputSection()) {
    ELFSection *RelaPltSec = getRelaPLT()->getOutputSection()->getSection();
    IRelativeStart->setValue(RelaPltSec->getAddr());
    IRelativeEnd->setValue(RelaPltSec->getAddr() + RelaPltSec->getSize());
    addSectionInfo(IRelativeStart, getRelaPLT());
    addSectionInfo(IRelativeEnd, getRelaPLT());
  }
}

void GNULDBackend::provideSymbols() {
  // PROVIDE symbols which are directly referenced by the user
  std::vector<ResolveInfo *> DirectlyReferencedProvideSyms;
  // PROVIDE symbols upon which directly referenced PROVIDE symbols
  // depend on.
  std::unordered_set<std::string> IndirectlyReferencedProvideSyms;
  for (auto &G : LinkModule.getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    // Check if linker script/target can provide definition
    if (R->isUndef()) {
      LDSymbol *Sym = canProvideSymbol(R);
      if (Sym && ProvideMap.find(R->getNameData()) != ProvideMap.end())
        DirectlyReferencedProvideSyms.push_back(R);
    }
  }
  for (const ResolveInfo *R : DirectlyReferencedProvideSyms)
    findIndirectlyReferencedProvideSyms(R->getNameData(),
                                        IndirectlyReferencedProvideSyms);
  for (const std::string &SymName : IndirectlyReferencedProvideSyms)
    canProvideSymbol(SymName);
}

void GNULDBackend::findIndirectlyReferencedProvideSyms(
    llvm::StringRef SymName,
    std::unordered_set<std::string> &IndirectReferenceProvideSyms) {
  const NamePool &NP = LinkModule.getNamePool();
  auto assign = LinkModule.getAssignmentForSymbol(SymName);
  // This happens when an undefined symbol is used in the PROVIDE command.
  // PROVIDE(sym = UNDEF_SYM)
  // UNDEF_SYM does not have any corresponding assignment expression.
  if (!assign)
    return;
  std::unordered_set<std::string> ReferencedSymNames;
  for (const std::string &Name : assign->getSymbolNames()) {
    if (!IndirectReferenceProvideSyms.count(Name) && !NP.findInfo(Name)) {
      IndirectReferenceProvideSyms.insert(Name);
      findIndirectlyReferencedProvideSyms(Name, IndirectReferenceProvideSyms);
    }
  }
}

uint64_t GNULDBackend::finalizeTLSSymbol(LDSymbol *Symbol) {
  // Dont finalize TLS symbols with Partial Link.
  if (getConfig().isLinkPartial()) {
    if (!Symbol->hasFragRef())
      return Symbol->getValue();
    return Symbol->getFragRef()->getOutputOffset(LinkModule, getConfig());
  }

  // ignore if symbol has no fragRef
  // FIXME: This is probably wrong. If a symbol does not have a fragment ref
  // that implies the symbol is undefined, in that case, the symbol index should
  // be 0 instead of 1 (true).
  if (!Symbol->hasFragRef())
    return true;

  // the value of a TLS symbol is the offset to the TLS segment
  std::vector<ELFSegment *> tls_segs =
      getELFSegmentTable().getSegments(llvm::ELF::PT_TLS);
  if (!tls_segs.size()) {
    getConfig().raise(Diag::no_pt_tls_segment);
    return false;
  }
  // TLS symbol values are relative to the beginning of the complete TLS
  // image. PHDRS order is not necessarily virtual-address order.
  auto OptLowestTLSSegVirtualAddr = getLowestTLSSegmentVirtualAddr();
  if (!OptLowestTLSSegVirtualAddr) {
    getConfig().raise(Diag::error_empty_pt_tls_segment);
    return false;
  }

  uint64_t Value =
      Symbol->getFragRef()->getOutputOffset(LinkModule, getConfig());
  uint64_t Addr = Symbol->getFragRef()->getOutputELFSection()->getAddr();
  return Value + Addr - OptLowestTLSSegVirtualAddr.value();
}

// PHDRS order need not match virtual-address order. Empty segments do not
// contribute to the static TLS image or its alignment.
std::optional<uint64_t> GNULDBackend::getLowestTLSSegmentVirtualAddr() const {
  const auto &TLSSegments = getELFSegmentTable().getSegments(llvm::ELF::PT_TLS);
  std::optional<uint64_t> MinVirtualAddr;
  for (const auto &S : TLSSegments) {
    if (S->getMemsz() == 0)
      continue;
    if (!MinVirtualAddr || S->getVaddr() < *MinVirtualAddr)
      MinVirtualAddr = S->getVaddr();
  }
  return MinVirtualAddr;
}

std::optional<uint64_t> GNULDBackend::getMaxTLSSegmentAlign() const {
  const auto &TLSSegments = getELFSegmentTable().getSegments(llvm::ELF::PT_TLS);
  std::optional<uint64_t> TLSAlign;
  for (const auto &S : TLSSegments) {
    if (S->getMemsz() == 0)
      continue;
    TLSAlign = std::max(TLSAlign.value_or(0), S->getAlign());
  }
  return TLSAlign;
}

void GNULDBackend::computeTPToExecutableTLSBlockOffset() {
  ASSERT(getTLSVariant() == TLSVariant::TLSVariantI,
         "The default computeTPToExecutableTLSBlockOffset implementation "
         "only supports TLS variant 1; variant 2 targets must override it.");
  TPToExecutableTLSBlockOffset = std::nullopt;
  auto OptLowestTLSSegVirtualAddr = getLowestTLSSegmentVirtualAddr();
  auto OptMaxTLSSegAlignment = getMaxTLSSegmentAlign();
  if (!OptLowestTLSSegVirtualAddr || !OptMaxTLSSegAlignment)
    return;
  uint64_t TCBSize = getTCBSize();
  uint64_t PaddingSize =
      (*OptLowestTLSSegVirtualAddr - TCBSize) & (*OptMaxTLSSegAlignment - 1);
  TPToExecutableTLSBlockOffset = TCBSize + PaddingSize;
}

/// sizeShstrtab - compute the size of .shstrtab
void GNULDBackend::sizeShstrtab() {
  eld::RegisterTimer T("Compute the size of .shstrtab", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  size_t shstrtab = 0;
  // compute the size of .shstrtab section.
  Module::const_iterator sect, SectEnd = LinkModule.end();
  for (sect = LinkModule.begin(); sect != SectEnd; ++sect) {
    shstrtab += (*sect)->getName().size() + 1;
  } // end of for
  getShStrTab()->setSize(shstrtab);
}

bool GNULDBackend::canSkipSymbolFromExport(ResolveInfo *R, bool IsEntry) const {
  const auto &found = SymbolScopes.find(R);
  if (found != SymbolScopes.end() && !(found->second->isGlobal()))
    return true;
  if (R->isUndef() && R->getResolvedOrigin() &&
      R->getResolvedOrigin()->isInternal())
    return true;
  if (R->exportToDyn())
    return false;
  // For PIE, only symbols that really need to be exported are the only ones
  // that can be exported. Dynamic List will control this as well.
  // --export-dynamic is an explicit request to export all globals, so it
  // overrides this default restriction.
  if (getConfig().getOptions().isPIE() && !IsEntry &&
      !getConfig().getOptions().getExportDynamic())
    return true;
  if (R->isAbsolute() && found == SymbolScopes.end())
    return true;
  if (R->isLocal() || R->isDyn() || R->isHidden())
    return true;
  if (R->isCommon())
    return false;
  return false;
}

bool GNULDBackend::applyVersionScriptScopes() {
  eld::RegisterTimer T("Apply Version Script Scopes", "Output Symbols",
                       getConfig().getOptions().printTimingStats());
  if (SymbolScopes.empty())
    return true;
  for (auto &I : LinkModule.getNamePool().getGlobals()) {
    ResolveInfo *R = I.getValue();
    const auto &found = SymbolScopes.find(R);
    if (found != SymbolScopes.end() && !(found->second->isGlobal()) &&
        !R->isUndef() && !R->isDyn()) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      if (getConfig().getPrinter()->traceSymbolVersioning())
        getConfig().raise(Diag::trace_clear_export_due_to_local_scope)
            << R->getNameData();
#endif
      R->clearExportToDyn();
    }
  }
  return true;
}

bool GNULDBackend::SetSymbolsToBeExported() {
  eld::RegisterTimer T("Set Symbols to be Exported", "Output Symbols",
                       getConfig().getOptions().printTimingStats());
  // If we are not building a forced dynamic executable, dont build any dynamic
  // namepools.
  if (getConfig().isStaticLink() && !getConfig().getOptions().getForceDynamic())
    return false;

  applyVersionScriptScopes();

  // The entry symbol "main" if found, needs to be exported too!
  if (getConfig().getOptions().isPIE() ||
      getConfig().getOptions().getForceDynamic()) {
    LDSymbol *entry_sym = LinkModule.getNamePool().findSymbol("main");
    if ((entry_sym != nullptr) && (entry_sym->hasFragRef())) {
      if (!canSkipSymbolFromExport(entry_sym->getResolveInfo(), true))
        entry_sym->getResolveInfo()->setExportToDyn();
    }
  }

  // Symbols specified with --export-dynamic-symbol must be exported if they
  // are defined
  auto &DynExpSymbols = getConfig().getOptions().getExportDynSymList();
  for (const auto &S : DynExpSymbols) {
    LDSymbol *Sym = LinkModule.getNamePool().findSymbol(S->getName());
    assert(Sym != nullptr);
    ResolveInfo *RInfo = Sym->getResolveInfo();
    if (!RInfo->isUndef() && RInfo->getBinding() != ResolveInfo::Local &&
        RInfo->getVisibility() == ResolveInfo::Default && !Sym->shouldIgnore())
      RInfo->setExportToDyn();
  }

  // The default set of symbols that can be exported are symbols that have a
  // dynamic relocation.
  ELFSection *RelDyn = getRelaDyn();
  for (auto &R : RelDyn->getRelocations()) {
    if (hasSymInfo(R))
      R->getSymInfo()->setExportToDyn();
  }

  for (auto &P : getRelaPLT()->getRelocations()) {
    if (hasSymInfo(P))
      P->getSymInfo()->setExportToDyn();
  }

  // The linker will export all globals only if exportDynamic or
  bool ExportAllGlobals = (getConfig().getOptions().getExportDynamic() ||
                           getConfig().isSharedLibraryOrPIE());
  if (!ExportAllGlobals)
    return true;
  for (auto &R : LinkModule.getSymbols()) {
    if (canSkipSymbolFromExport(R))
      continue;
    R->setExportToDyn();
  }

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  for (auto &R : LinkModule.getSymbols()) {
    if (R->exportToDyn() && R->getName().contains("@")) {
      ResolveInfo *NonVerSym =
          LinkModule.getNamePool().findInfo(R->getNonVersionedName().str());
      if (NonVerSym) {
        auto NonVerSymScope = SymbolScopes.find(NonVerSym);
        // Only clear export for the non-versioned alias when the
        // version script explicitly marks it local. If there is no
        // scope information, keep the export to satisfy relocations
        // against the unversioned name (e.g., foo).
        if (NonVerSymScope != SymbolScopes.end() &&
            NonVerSymScope->second->isLocal())
          NonVerSym->clearExportToDyn();
      }
    }
  }
#endif
  return true;
}

void GNULDBackend::sizeDynNamePools() {
  if (!SetSymbolsToBeExported())
    return;

  typedef std::vector<ResolveInfo *>::iterator RIter;

  std::vector<ResolveInfo *> &RVect = LinkModule.getSymbols();

  // Partition the symbols so that all symbols that need to be exported are to
  // the end of the table.
  RIter PartitionBegin;
  {
    eld::RegisterTimer T("Partition Symbols for Export", "Output Symbols",
                         getConfig().getOptions().printTimingStats());
    PartitionBegin =
        std::stable_partition(RVect.begin(), RVect.end(),
                              [](ResolveInfo *R) { return !R->exportToDyn(); });

    DynamicSymbols.push_back(LDSymbol::null()->getResolveInfo());

    // Copy all the DynamicSymbols.
    std::copy(PartitionBegin, RVect.end(), std::back_inserter(DynamicSymbols));

    // Deterministic .dynsym order: undefined symbols first, then defined;
    // within each group by (input ordinal, input .symtab index).
    auto Cmp = [](const ResolveInfo *A, const ResolveInfo *B) -> bool {
      bool UndA = A->isUndef() || A->isDyn();
      bool UndB = B->isUndef() || B->isDyn();
      if (UndA != UndB)
        return UndA;
      auto OrdA = A->getResolvedOrigin()->getInput()->getInputOrdinal();
      auto OrdB = B->getResolvedOrigin()->getInput()->getInputOrdinal();
      if (OrdA != OrdB)
        return OrdA < OrdB;
      return A->getOutputSymbol()->getSymbolIndex() <
             B->getOutputSymbol()->getSymbolIndex();
    };
    // Skip the null symbol at index 0.
    llvm::stable_sort(
        llvm::make_range(DynamicSymbols.begin() + 1, DynamicSymbols.end()),
        Cmp);
  }

  {
    eld::RegisterTimer T("Create System V Fragments", "Output Symbols",
                         getConfig().getOptions().printTimingStats());
    // Create a SysV Fragment.
    if (SysVHash) {
      Fragment *F = nullptr;
      if (getConfig().getTargetOptions().is32Bits())
        F = make<SysVHashFragment<llvm::object::ELF32LE>>(SysVHash,
                                                          DynamicSymbols);
      else
        F = make<SysVHashFragment<llvm::object::ELF64LE>>(SysVHash,
                                                          DynamicSymbols);
      SysVHash->addFragmentAndUpdateSize(F);
    }
  }

  {
    eld::RegisterTimer T("GNU Hash Fragments", "Output Symbols",
                         getConfig().getOptions().printTimingStats());
    // Create a GNU Hash Fragment.
    if (GNUHash) {
      Fragment *F = nullptr;
      if (getConfig().getTargetOptions().is32Bits())
        F = make<GNUHashFragment<llvm::object::ELF32LE>>(GNUHash,
                                                         DynamicSymbols);
      else
        F = make<GNUHashFragment<llvm::object::ELF64LE>>(GNUHash,
                                                         DynamicSymbols);
      GNUHash->addFragmentAndUpdateSize(F);
    }
  }

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (!validateVersionedSymbolsAndAddImplicitNodes())
    return;

  if (!shouldEmitVersioningSections())
    return;

  assignOutputVersionIDs();
  if (!getConfig().getDiagEngine()->diagnose())
    return;

  const DiagnosticPrinter *DP = LinkModule.getPrinter();

  if (GNUVerSymSection) {
    if (DP->traceSymbolVersioning())
      getConfig().raise(Diag::trace_creating_symbol_versioning_fragment)
          << GNUVerSymSection->getName();
    Fragment *F = make<GNUVerSymFragment>(GNUVerSymSection, DynamicSymbols, 2);
    GNUVerSymSection->addFragmentAndUpdateSize(F);
  }

  DiagnosticEngine *DE = getConfig().getDiagEngine();

  if (GNUVerDefSection) {
    if (DP->traceSymbolVersioning())
      getConfig().raise(Diag::trace_creating_symbol_versioning_fragment)
          << GNUVerDefSection->getName();
    GNUVerDefFragment *F =
        make<GNUVerDefFragment>(GNUVerDefSection, sizeof(uint32_t));
    bool Is32Bits = getConfig().getTargetOptions().is32Bits();
    if (Is32Bits)
      F->computeVersionDefs<llvm::object::ELF32LE>(LinkModule, getConfig(),
                                                   DynamicStrings, *DE);
    else
      F->computeVersionDefs<llvm::object::ELF64LE>(LinkModule, getConfig(),
                                                   DynamicStrings, *DE);
    GNUVerDefSection->addFragmentAndUpdateSize(F);
    GNUVerDefFrag = F;
    GNUVerDefSection->setInfo(F->getDefCount());
  }

  if (GNUVerNeedSection) {
    if (DP->traceSymbolVersioning())
      getConfig().raise(Diag::trace_creating_symbol_versioning_fragment)
          << GNUVerNeedSection->getName();
    GNUVerNeedFragment *F =
        make<GNUVerNeedFragment>(GNUVerNeedSection, sizeof(uint32_t));
    bool Is32Bits = getConfig().getTargetOptions().is32Bits();
    if (Is32Bits)
      F->computeVersionNeeds<llvm::object::ELF32LE>(
          LinkModule.getDynLibraryList(), DynamicStrings, *DE);
    else
      F->computeVersionNeeds<llvm::object::ELF64LE>(
          LinkModule.getDynLibraryList(), DynamicStrings, *DE);
    GNUVerNeedSection->addFragmentAndUpdateSize(F);
    GNUVerNeedFrag = F;
    GNUVerNeedSection->setInfo(F->getNeedCount());
  }
#endif
}

void GNULDBackend::createEhFrameFillerAndHdrFragment() {
  eld::RegisterTimer T("Create EhFrame Hdr Output Section", "Perform Layout",
                       getConfig().getOptions().printTimingStats());

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  // The LSB standard does not allow a .eh_frame section with zero
  // Call Frame Information records. glibc unwind-dw2-fde.c
  // classify_object_over_fdes expects there is a CIE record length 0 as a
  // terminator. Thus we add one unconditionally.
  if (!EhFrameFillerSection->hasFragments()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::verbose_ehframe_log) << "Creating EhFrame Filler";

    Fragment *EhFrameFillerFragment =
        make<FillFragment>(getModule(), 0, 4, EhFrameFillerSection);
    EhFrameFillerSection->addFragmentAndUpdateSize(EhFrameFillerFragment);
  }

  if (!EhFrameHeaderFragment && EhFrameHeaderSection) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::verbose_ehframe_log) << "Creating EhFrame Hdr";
    EhFrameHeaderFragment =
        make<EhFrameHdrFragment>(EhFrameHeaderSection, EhFrameHdrContainsTable,
                                 getConfig().getTargetOptions().is64Bits());
    if (LayoutInfo)
      LayoutInfo->recordFragment(EhFrameHeaderSection->getInputFile(),
                                 EhFrameHeaderSection, EhFrameHeaderFragment);
    EhFrameHeaderSection->addFragmentAndUpdateSize(EhFrameHeaderFragment);
  }
}

void GNULDBackend::createSFrameFragment() {
  if (!SFrameOutputSection)
    return;
  if (SFrameDataFragment)
    return;
  // If the output .sframe section has no content from input sections,
  // there is nothing to do.
  if (!SFrameOutputSection->hasFragments())
    return;
  if (LinkModule.getPrinter()->isVerbose())
    getConfig().raise(Diag::verbose_sframe_log) << "SFrame section created";
}

void GNULDBackend::sizeDynamic() {
  eld::RegisterTimer T("Create Dynamic Output Section", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  if (getConfig().isStaticLink() &&
      !getConfig().getOptions().getForceDynamic()) {
    return;
  }
  size_t SymIdx = 0;
  for (auto &DynSym : DynamicSymbols) {
    DynSymIndexMap[DynSym->getOutputSymbol()] = SymIdx;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    std::string SymName = DynSym->getNonVersionedName().str();
#else
    std::string SymName = std::string(DynSym->getNameData());
#endif
    DynamicStrings->addString(SymName);
    ++SymIdx;
  }
  if (getConfig().isSharedLibraryOrPIE()) {
    if (!getConfig().getOptions().getSOName().empty())
      DynamicStrings->addString(getConfig().getOptions().getSOName());
  }

  // add DT_NEEDED
  std::unordered_set<MemoryArea *> AddedLibs;
  for (auto &lib : LinkModule.getDynLibraryList()) {
    if (llvm::dyn_cast<ELFFileBase>(lib)->isELFNeeded()) {
      const ELFDynObjectFile *DynObjFile = llvm::cast<ELFDynObjectFile>(lib);
      if (AddedLibs.count(DynObjFile->getInput()->getMemArea()))
        continue;
      AddedLibs.insert(DynObjFile->getInput()->getMemArea());
      std::size_t SONameOffset =
          DynamicStrings->addString(DynObjFile->getSOName());
      auto DTEntry = getDynamicTable()->reserveNeedEntry();
      DTEntry->Tag = llvm::ELF::DT_NEEDED;
      DTEntry->Value = SONameOffset;
    }
  }

  // add DT_RUNPATH
  if (!getConfig().getOptions().getRpathList().empty()) {
    auto DTEntry = getDynamicTable()->reserveNeedEntry();
    std::string RunPath;
    auto RPaths = getConfig().getOptions().getRPathRange();
    for (auto RPath = RPaths.begin(); RPath != RPaths.end(); ++RPath) {
      RunPath += *RPath;
      if ((RPath + 1) != RPaths.end())
        RunPath += ":";
    }
    std::size_t RunPathOffset = DynamicStrings->addString(RunPath);
    DTEntry->Tag = llvm::ELF::DT_RUNPATH;
    DTEntry->Value = RunPathOffset;
  }
}

void GNULDBackend::reserveDynamic() {
  if (getConfig().isStaticLink() && !getConfig().getOptions().getForceDynamic())
    return;
  getDynamicTable()->reserveEntries(*this, DynamicStrings, LinkModule);
}

void GNULDBackend::initSymTab() {
  eld::RegisterTimer T("Initialize Symbol Table", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  getShStrTab()->setSize(0x1);

  if (getConfig().getOptions().getStripSymbolMode() ==
      GeneralOptions::StripAllSymbols)
    return;

  getStrTab()->setSize(1);
  if (getConfig().getTargetOptions().is32Bits())
    getSymTab()->setSize(sizeof(llvm::ELF::Elf32_Sym));
  else
    getSymTab()->setSize(sizeof(llvm::ELF::Elf64_Sym));
  if (LinkModule.size() >= llvm::ELF::SHN_LORESERVE)
    getSymTabShndxr()->setSize(4);
}

void GNULDBackend::sizeSymTab() {
  eld::RegisterTimer T("Create Symbol Table", "Perform Layout",
                       getConfig().getOptions().printTimingStats());

  GeneralOptions::StripSymbolMode S =
      getConfig().getOptions().getStripSymbolMode();

  if (S == GeneralOptions::StripAllSymbols)
    return;

  bool IsStripLocal = (S == GeneralOptions::StripLocals);
  bool IsStripTemporaries = (S == GeneralOptions::StripTemporaries);

  size_t Strtab = 1;
  std::vector<ResolveInfo *> &RVect = LinkModule.getSymbols();
  uint64_t NumSymbols = 0;
  for (auto &Sym : RVect) {
    if ((IsStripLocal && NumSymbols && Sym->isLocal()) ||
        (IsStripTemporaries && Sym->isLocal() &&
         llvm::StringRef(Sym->getNameData()).starts_with(".L")) ||
        SymbolsToRemove.count(Sym)) {
      continue;
    }
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    // Suppressed non-canonical versioned aliases are filtered upstream by
    // ObjectLinker::addSymbolToOutput and must not reach here.
    assert(!isNonCanonicalVersionedSym(Sym) &&
           "non-canonical versioned sym leaked past addSymbolToOutput");
    std::string SymName = getSymbolTableName(*Sym);
#else
    std::string SymName = Sym->getOutputSymbol()->getNameData();
#endif
    Strtab += SymName.size() + 1;
    ++NumSymbols;
  }
  getStrTab()->setSize(Strtab);
  if (getConfig().getTargetOptions().is32Bits())
    getSymTab()->setSize(++NumSymbols * sizeof(llvm::ELF::Elf32_Sym));
  else
    getSymTab()->setSize(++NumSymbols * sizeof(llvm::ELF::Elf64_Sym));
  if (getSymTabShndxr()->getSize()) {
    getSymTabShndxr()->setSize(NumSymbols * 4);
  } else {
    assert(LinkModule.size() < llvm::ELF::SHN_LORESERVE &&
           "Didn't reserve extended symbol section");
  }
}

bool GNULDBackend::readSection(InputFile &Input, ELFSection *Section) {
  Fragment *SectionFragment = nullptr;
  static LayoutInfo *Layout = getModule().getLayoutInfo();
  // Constant-data dedup is modeled as a dedicated fragment kind only for
  // non-partial links. Partial links must preserve merge inputs as-is.
  if (Section->isMergeData() && Section->getEntSize() != 0 &&
      getConfig().getOptions().getMergeConstants() &&
      !getConfig().isLinkPartial()) {
    auto *MergeData = make<MergeDataFragment>(Section);
    if (!MergeData->readConstants(getConfig()))
      return false;
    SectionFragment = MergeData;
  } else if (!Section->getSize() || Section->isNoBits()) {
    SectionFragment = make<FillFragment>(getModule(), 0, Section->getSize(),
                                         Section, Section->getAddrAlign());
  } else {
    llvm::StringRef Contents =
        Input.getSlice(Section->getOffset(), Section->getSize());
    if (Section->getKind() == LinkerSectionKind::EhFrame)
      SectionFragment = make<EhFrameFragment>(Contents, Section);
    else
      SectionFragment = make<RegionFragment>(
          Contents, Section, Fragment::Type::Region, Section->getAddrAlign());
  }
  Section->addFragment(SectionFragment);
  if (Layout)
    Layout->recordFragment(&Input, Section, SectionFragment);
  return SectionFragment;
}

// emit section data.
eld::Expected<uint64_t> GNULDBackend::emitSection(ELFSection *Section,
                                                  MemoryRegion &Region) const {
  if (!Section->hasSectionData())
    return Region.size();

  for (auto *SectionFragment : Section->getFragmentList()) {
    eld::Expected<void> EmitResult =
        SectionFragment->emit(Region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(EmitResult);
  }

  return Region.size();
}

void GNULDBackend::markSymbolForRemoval(const ResolveInfo *S) {
  SymbolsToRemove.insert(S);
}

/// emitSymbol32 - emit an ELF32 symbol
void GNULDBackend::emitSymbol32(llvm::ELF::Elf32_Sym &Sym, LDSymbol *Symbol,
                                char *Strtab, size_t StringTableSize,
                                size_t SymtabIdx, bool IsDynSymTab) {
  if (Symbol->getType() == ResolveInfo::Section)
    Sym.st_name = 0;
  else {
    if (IsDynSymTab) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string Name = Symbol->getNonVersionedName().str();
#else
      std::string Name = std::string(Symbol->getNameData());
#endif
      auto OptSymNameOffset = DynamicStrings->getStringOffset(Name);
      ASSERT(OptSymNameOffset.has_value(),
             "Symbol name must be present in .dynstr!");
      Sym.st_name = OptSymNameOffset.value();
    } else {
      Sym.st_name = StringTableSize;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string SymtabName = getSymbolTableName(*Symbol->getResolveInfo());
      strcpy((Strtab + StringTableSize), SymtabName.c_str());
#else
      strcpy((Strtab + StringTableSize), Symbol->getNameData());
#endif
    }
  }
  if ((Symbol->getResolveInfo()->isUndef()) || (Symbol->isDyn()))
    Sym.st_value = 0;
  else
    Sym.st_value = Symbol->getValue();
  Sym.st_size = getSymbolSize(Symbol);
  Sym.st_info = getSymbolInfo(Symbol);
  Sym.st_other = Symbol->getVisibility();
  Sym.st_shndx = getSymbolShndx(Symbol).first;
}

/// emitSymbol64 - emit an ELF64 symbol
void GNULDBackend::emitSymbol64(llvm::ELF::Elf64_Sym &Sym, LDSymbol *Symbol,
                                char *Strtab, size_t StringTableSize,
                                size_t SymtabIdx, bool IsDynSymTab) {
  if (Symbol->getType() == ResolveInfo::Section)
    Sym.st_name = 0;
  else {
    if (IsDynSymTab) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string Name = Symbol->getNonVersionedName().str();
#else
      std::string Name = std::string(Symbol->getNameData());
#endif
      auto OptSymNameOffset = DynamicStrings->getStringOffset(Name);
      ASSERT(OptSymNameOffset.has_value(),
             "Symbol name (" + Name + ") must be present in .dynstr!");
      Sym.st_name = OptSymNameOffset.value();
    } else {
      Sym.st_name = StringTableSize;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string SymtabName = getSymbolTableName(*Symbol->getResolveInfo());
      strcpy((Strtab + StringTableSize), SymtabName.c_str());
#else
      strcpy((Strtab + StringTableSize),
             std::string(Symbol->getNameData()).data());
#endif
    }
  }
  if ((Symbol->getResolveInfo()->isUndef()) || (Symbol->isDyn()))
    Sym.st_value = 0;
  else
    Sym.st_value = Symbol->getValue();
  Sym.st_size = getSymbolSize(Symbol);
  Sym.st_info = getSymbolInfo(Symbol);
  Sym.st_other = Symbol->getVisibility();
  Sym.st_shndx = getSymbolShndx(Symbol).first;
}

/// emitRegNamePools - emit regular name pools - .symtab, .strtab
///
/// the size of these tables should be computed before layout
/// layout should computes the start offset of these tables
eld::Expected<void>
GNULDBackend::emitRegNamePools(llvm::FileOutputBuffer &Output) {
  {
    eld::RegisterTimer T("Sort Symbols", "Emit Output File",
                         getConfig().getOptions().printTimingStats());
    LinkModule.sortSymbols();
  }
  // Emit SymDef Information.
  {
    eld::RegisterTimer T("Emit SymDef Information", "Emit Output File",
                         getConfig().getOptions().printTimingStats());
    if (getConfig().getOptions().getSymDef()) {
      std::unique_ptr<SymDefWriter> Writer(new SymDefWriter(getConfig()));
      eld::Expected<void> E = Writer->init();
      if (!E)
        return E;
      Writer->writeSymDef(LinkModule);
    }
  }

  GeneralOptions::StripSymbolMode S =
      getConfig().getOptions().getStripSymbolMode();

  if (S == GeneralOptions::StripAllSymbols)
    return {};

  bool IsStripLocal = (S == GeneralOptions::StripLocals);
  bool IsStripTemporaries = (S == GeneralOptions::StripTemporaries);

  // Check if we have symbol tables
  if (!getSymTab())
    return {};

  ELFSection &SymtabSect = *getSymTab();
  ELFSection &StrtabSect = *getStrTab();

  MemoryRegion symtab_region =
      getFileOutputRegion(Output, SymtabSect.getOffset(), SymtabSect.getSize());
  MemoryRegion strtab_region =
      getFileOutputRegion(Output, StrtabSect.getOffset(), StrtabSect.getSize());

  // set up symtab_region
  llvm::ELF::Elf32_Sym *symtab32 = nullptr;
  llvm::ELF::Elf64_Sym *symtab64 = nullptr;
  if (getConfig().getTargetOptions().is32Bits())
    symtab32 = (llvm::ELF::Elf32_Sym *)symtab_region.begin();
  else if (getConfig().getTargetOptions().is64Bits())
    symtab64 = (llvm::ELF::Elf64_Sym *)symtab_region.begin();
  else {
    getConfig().raise(Diag::unsupported_bitclass)
        << getConfig().getTargetOptions().getTriple().str()
        << getConfig().getTargetOptions().getBitClass();
  }
  char *Strtab = (char *)strtab_region.begin();

  // emit the first ELF symbol
  if (getConfig().getTargetOptions().is32Bits())
    emitSymbol32(symtab32[0], LDSymbol::null(), Strtab, 0, 0,
                 /*IsDynSymTab=*/false);
  else
    emitSymbol64(symtab64[0], LDSymbol::null(), Strtab, 0, 0,
                 /*IsDynSymTab=*/false);

  SymIndexMap[LDSymbol::null()] = 0;

  size_t SymIdx = 1;
  size_t strtabsize = 1;

  std::vector<ResolveInfo *> &symbols = LinkModule.getSymbols();
  std::optional<size_t> FirstNonLocal;
  for (auto &S : symbols) {
    SymIndexMap[S->getOutputSymbol()] = SymIdx;
    // Null symbol is already emitted.
    if ((IsStripLocal && S->isLocal()) ||
        (IsStripTemporaries && S->isLocal() &&
         llvm::StringRef(S->getNameData()).starts_with(".L")) ||
        SymbolsToRemove.count(S)) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::stripping_symbol) << S->getNameData();
      continue;
    }
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    // Suppressed non-canonical versioned aliases are filtered upstream by
    // ObjectLinker::addSymbolToOutput and must not reach here.
    assert(!isNonCanonicalVersionedSym(S) &&
           "non-canonical versioned sym leaked past addSymbolToOutput");
#endif
    if (getConfig().getTargetOptions().is32Bits())
      emitSymbol32(symtab32[SymIdx], S->getOutputSymbol(), Strtab, strtabsize,
                   SymIdx,
                   /*IsDynSymTab=*/false);
    else
      emitSymbol64(symtab64[SymIdx], S->getOutputSymbol(), Strtab, strtabsize,
                   SymIdx,
                   /*IsDynSymTab=*/false);
    if (getSymbolBinding(S->getOutputSymbol()) != llvm::ELF::STB_LOCAL &&
        !FirstNonLocal)
      FirstNonLocal = SymIdx;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    std::string SymName = getSymbolTableName(*S);
#else
    std::string SymName = std::string(S->getNameData());
#endif
    strtabsize += SymName.length() + 1;
    ++SymIdx;
  }
  if (FirstNonLocal)
    SymtabSect.setInfo(*FirstNonLocal);

  ELFSection &SymtabShndxrSect = *getSymTabShndxr();
  if (SymtabShndxrSect.getSize()) {
    MemoryRegion symtab_shndxr_region = getFileOutputRegion(
        Output, SymtabShndxrSect.getOffset(), SymtabShndxrSect.getSize());
    unsigned *symtab_shndxr =
        reinterpret_cast<unsigned *>(symtab_shndxr_region.begin());
    symtab_shndxr[0] = 0;
    size_t SymIdx = 1;
    for (auto &S : symbols) {
      symtab_shndxr[SymIdx] = getSymbolShndx(S->getOutputSymbol()).second;
      ++SymIdx;
    }
  }
  return {};
}

/// getSectionOrder
unsigned int
GNULDBackend::getSectionOrder(const ELFSection &SectionHeader) const {
  bool LinkerScriptHasSectionsCommand =
      LinkModule.getScript().getLinkerScriptHasSectionsCommand();
  llvm::StringRef SectionName = SectionHeader.getName();

  // nullptr section should be the "1st" section
  if (LinkerSectionKind::Null == SectionHeader.getKind())
    return SHO_nullptr;

  if (&SectionHeader == getShStrTab())
    return SHO_SHSTRTAB;

  if (&SectionHeader == getSymTab())
    return SHO_SYMTAB;

  if (&SectionHeader == getSymTabShndxr())
    return SHO_SYMTAB_SHNDX;

  if (&SectionHeader == getStrTab())
    return SHO_STRTAB;

  if (SectionHeader.isGroupKind())
    return SHO_GROUP;

  if (SectionHeader.getName() == ".start")
    return SHO_START;

  if (SectionHeader.getName() == ".hash")
    return SHO_NAMEPOOL;

  if (SectionHeader.getName() == ".gnu.hash")
    return SHO_NAMEPOOL;

  if (SectionHeader.getName() == ".dynstr")
    return SHO_NAMEPOOL;

  if (SectionHeader.getName() == ".dynsym")
    return SHO_NAMEPOOL;

  if (SectionHeader.getName() == ".dynamic")
    return SHO_RELRO;

  // if the section is not ALLOC, lay it out until the last possible moment
  if (0 == (SectionHeader.getFlags() & llvm::ELF::SHF_ALLOC)) {
    return SHO_UNDEFINED;
  }

  bool IsWrite = (SectionHeader.getFlags() & llvm::ELF::SHF_WRITE) != 0;
  bool IsExec = (SectionHeader.getFlags() & llvm::ELF::SHF_EXECINSTR) != 0;
  // TODO: need to take care other possible output sections
  switch (SectionHeader.getKind()) {
  case LinkerSectionKind::Common:
  case LinkerSectionKind::Internal:
  case LinkerSectionKind::OutputSectData:
  case LinkerSectionKind::Regular:
    if (IsExec) {
      if (!LinkerScriptHasSectionsCommand && SectionName == ".init")
        return SHO_INIT;
      if (!LinkerScriptHasSectionsCommand && SectionName == ".fini")
        return SHO_FINI;
      if (SectionName == ".plt")
        return SHO_PLT;
      return SHO_TEXT;
    } else {
      if (getConfig().getOptions().hasRelro()) {
        if (SectionName == ".data.rel.ro.local")
          return SHO_RELRO_LOCAL;

        // We can use the same function isRELRO for both cases, but we need to
        // also determine the case of Partial RELRO versus Full RELRO. This code
        // is mainly duplicated to assume that.
        // .tbss uses SHO_RELRO for ordering only, so it is placed adjacent to
        // .tdata (also SHO_RELRO) as required for a contiguous PT_TLS.
        // It is NOT a RELRO section for segment-membership purposes; see
        // isRelROSection() which explicitly excludes .tbss.
        if (SectionName == ".ctors" || SectionName == ".data.rel.ro.local" ||
            SectionName == ".data.rel.ro" || SectionName == ".dtors" ||
            SectionName == ".fini_array" || SectionName == ".init_array" ||
            SectionName == ".tdata" || SectionName == ".tbss" ||
            SectionName == ".preinit_array" || SectionName == ".jcr" ||
            SectionName == ".dynamic")
          return SHO_RELRO;

        if (SectionName == ".got" || SectionName == ".got.plt")
          return SHO_RELRO_LAST;
      }

      if (!IsWrite)
        return SHO_RO;

      if (SectionHeader.isNoBits()) {
        if (SectionHeader.isTLS())
          return SHO_TLS_BSS;
        return SHO_BSS;
      }
      if (SectionHeader.isTLS()) {
        return SHO_TLS_DATA;
      }
      return SHO_DATA;
    }

  case LinkerSectionKind::MergeStr:
    if (SectionHeader.isAlloc())
      return SHO_RO;
    return SHO_UNDEFINED;

  case LinkerSectionKind::NamePool:
    // .gnu.version/.gnu.version_d/.gnu.version_r are ALLOC read-only sections
    // that belong with the dynamic name-pool region next to .dynsym, matching
    // GNU ld/lld. Without this case they fall through to SHO_UNDEFINED and get
    // placed after .data/.bss, stranding a read-only LOAD segment past the last
    // writable segment and corrupting the program break / load layout in the
    // older qemu versions.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  case LinkerSectionKind::SymbolVersion:
#endif
    return SHO_NAMEPOOL;
  case LinkerSectionKind::Relocation:
  case LinkerSectionKind::DynamicRelocation:
    if (SectionName == ".rel.plt" || SectionName == ".rela.plt")
      return SHO_REL_PLT;
    return SHO_RELOCATION;

  // get the order from target for target specific sections
  case LinkerSectionKind::Target:
    return getTargetSectionOrder(SectionHeader);

  // handle .interp and .note.* sections
  case LinkerSectionKind::Note:
  case LinkerSectionKind::StackNote: {
    if (SectionHeader.getName() == ".interp")
      return SHO_INTERP;
    else if (IsWrite)
      return SHO_RW_NOTE;
    return SHO_RO_NOTE;
  }

  case LinkerSectionKind::EhFrame:
    // set writable .eh_frame as relro
    if (IsWrite)
      return SHO_RELRO;
    LLVM_FALLTHROUGH;
  case LinkerSectionKind::EhFrameHdr:
  case LinkerSectionKind::GCCExceptTable:
  case LinkerSectionKind::SFrame:
    return SHO_EXCEPTION;

  case LinkerSectionKind::MetaData:
  case LinkerSectionKind::Debug:
  default:
    return SHO_UNDEFINED;
  }
}

bool GNULDBackend::isRelROSection(const ELFSection *Section) const {
  llvm::StringRef SectionName = Section->getName();
  if (!getConfig().getOptions().hasRelro())
    return false;
  // If GOT and GOTPLT sections are merged to form a single output section, then
  // the section is not part of a RELRO section if -z relro is specified.
  if (isGOTAndGOTPLTMerged() && SectionName == ".got" &&
      !getConfig().getOptions().hasNow())
    return false;
  // .tbss is SHT_NOBITS TLS BSS: it carries no file content and is not
  // covered by PT_GNU_RELRO.  Treating it as a RELRO section suppresses the
  // page-gap that separates the RELRO region from subsequent non-RELRO data
  // and prevents enable_RELRO from being cleared at the right point.
  if (SectionName == ".ctors" || SectionName == ".data.rel.ro.local" ||
      SectionName == ".data.rel.ro" || SectionName == ".dtors" ||
      SectionName == ".fini_array" || SectionName == ".got" ||
      SectionName == ".init_array" || SectionName == ".tdata" ||
      SectionName == ".preinit_array" || SectionName == ".jcr" ||
      SectionName == ".dynamic")
    return true;
  if (getConfig().getOptions().hasNow() && SectionName == ".got.plt")
    return true;
  return false;
}

bool GNULDBackend::isGOTAndGOTPLTMerged() const {
  ELFSection *GOTPLT = getGOTPLT();
  ELFSection *GOT = getGOT();
  return (GOTPLT && GOT &&
          (GOTPLT->getOutputSection() == GOT->getOutputSection()));
}

/// getSymbolSize
uint64_t GNULDBackend::getSymbolSize(LDSymbol *Symbol) const {
  // undefined and dynamic symbols should have zero size.
  if (Symbol->isDyn() || Symbol->getDesc() == ResolveInfo::Undefined)
    return 0x0;
  return Symbol->getResolveInfo()->getSize();
}

Relocation::Type GNULDBackend::getCopyRelType() const {
  return TargetDetails->getTargetRelocationType().CopyRelocType;
}

/// getSymbolBinding - compute the ELF st_info binding a symbol is emitted with.
/// sh_info of a symbol table must equal the index of the first symbol whose
/// emitted binding is not STB_LOCAL, so the scan that sets sh_info must use
/// this same classification (e.g. Absolute symbols emit as STB_GLOBAL).
uint8_t GNULDBackend::getSymbolBinding(LDSymbol *Symbol) const {
  uint8_t Bind = 0x0;
  if (Symbol->getResolveInfo()->isLocal())
    Bind = llvm::ELF::STB_LOCAL;
  else if (Symbol->getResolveInfo()->isGlobal())
    Bind = llvm::ELF::STB_GLOBAL;
  else if (Symbol->getResolveInfo()->isWeak())
    Bind = llvm::ELF::STB_WEAK;
  else if (Symbol->getResolveInfo()->isAbsolute()) {
    // eld's ResolveInfo binding enum stores "absolute-valued" as a distinct
    // binding, so isGlobal()/isWeak() are false here. In ELF this is really a
    // global symbol with SHN_ABS section, so emit STB_GLOBAL.
    Bind = llvm::ELF::STB_GLOBAL;
  }

  if (!getConfig().isLinkPartial() &&
      Symbol->getVisibility() == llvm::ELF::STV_INTERNAL)
    Bind = llvm::ELF::STB_LOCAL;

  return Bind;
}

/// getSymbolInfo
uint64_t GNULDBackend::getSymbolInfo(LDSymbol *Symbol) const {
  uint8_t Bind = getSymbolBinding(Symbol);

  uint32_t Type = Symbol->getResolveInfo()->getType();
  // if the IndirectFunc symbol (i.e., STT_GNU_IFUNC) is from dynobj, change
  // its type to Function
  if (Type == ResolveInfo::IndirectFunc && Symbol->isDyn())
    Type = ResolveInfo::Function;
  return (Type | (Bind << 4));
}

/// getSymbolValue - this function is called after layout()
uint64_t GNULDBackend::getSymbolValue(LDSymbol *Symbol) const {
  if (Symbol->isDyn())
    return 0x0;

  return Symbol->getValue();
}

ELFSection *GNULDBackend::getGOT() const { return GOTSection; }

ELFSection *GNULDBackend::getGOTPLT() const { return GOTPLTSection; }

ELFSection *GNULDBackend::getPLT() const { return PLTSection; }

void GNULDBackend::initDynamicSections(InputFile &InputFile,
                                       const DynamicSectionLayout &Layout) {
  if (GOTSection)
    return;

  bool IsRela = Layout.RelType == llvm::ELF::SHT_RELA;
  RelDynSection = LinkModule.createInternalSection(
      InputFile, LinkerSectionKind::DynamicRelocation,
      IsRela ? ".rela.dyn" : ".rel.dyn", Layout.RelType, llvm::ELF::SHF_ALLOC,
      Layout.RelAlign);
  RelPLTSection = LinkModule.createInternalSection(
      InputFile, LinkerSectionKind::DynamicRelocation,
      IsRela ? ".rela.plt" : ".rel.plt", Layout.RelType, llvm::ELF::SHF_ALLOC,
      Layout.RelAlign);

  auto Create = [&](std::string Name, uint32_t Flags, uint32_t Align) {
    return LinkModule.createInternalSection(
        InputFile, LinkerSectionKind::Internal, Name, llvm::ELF::SHT_PROGBITS,
        Flags, Align);
  };
  GOTSection = Create(".got", llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                      Layout.GOTAlign);
  GOTPLTSection =
      Create(".got.plt", llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
             Layout.GOTPLTAlign);
  PLTSection = Create(".plt", llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                      Layout.PLTAlign);

  RelPLTSection->setLink(GOTPLTSection);
  GOTSection->setExcludedFromGC();
  GOTPLTSection->setExcludedFromGC();
  PLTSection->setExcludedFromGC();
  RelDynSection->setExcludedFromGC();
  RelPLTSection->setExcludedFromGC();
}

ELFSection *GNULDBackend::getRelaDyn() const { return RelDynSection; }

ELFSection *GNULDBackend::getRelaPLT() const { return RelPLTSection; }

void GNULDBackend::reportErrorIfGOTIsDiscarded(ResolveInfo *R) const {
  ELFSection *GOT = getGOT();
  if (GOT && GOT->isIgnore()) {
    llvm::StringRef SymName = R->getNameData();
    std::string FileName = R->getResolvedOrigin()->getInput()->getName();
    getConfig().raise(Diag::error_discarded_dynamic_section_required)
        << SymName << FileName << ".got";
  }
}

void GNULDBackend::reportErrorIfPLTIsDiscarded(ResolveInfo *R) const {
  ELFSection *PLT = getPLT();
  if (PLT && PLT->isIgnore()) {
    llvm::StringRef SymName = R->getNameData();
    std::string FileName = R->getResolvedOrigin()->getInput()->getName();

    getConfig().raise(Diag::error_discarded_dynamic_section_required)
        << SymName << FileName << ".plt";
  }
}

void GNULDBackend::reportErrorIfGOTPLTIsDiscarded(ResolveInfo *R) const {
  ELFSection *GOTPLT = getGOTPLT();
  if (GOTPLT && GOTPLT->isIgnore()) {
    llvm::StringRef SymName = R->getNameData();
    std::string FileName = R->getResolvedOrigin()->getInput()->getName();
    getConfig().raise(Diag::error_discarded_dynamic_section_required)
        << SymName << FileName << ".got.plt";
  }
}

void GNULDBackend::traceGOTCreation(GOT::GOTType T,
                                    const ResolveInfo *R) const {
  if (R == nullptr)
    return;
  if ((getConfig().getOptions().isSymbolTracingRequested() &&
       getConfig().getOptions().traceSymbol(*R)) ||
      LinkModule.getPrinter()->traceDynamicLinking())
    getConfig().raise(Diag::create_got_entry)
        << GOT::getGOTTypeAsStr(T) << R->getNameData();
}

void GNULDBackend::tracePLTCreation(const ResolveInfo *R) const {
  if (R == nullptr)
    return;
  if ((getConfig().getOptions().isSymbolTracingRequested() &&
       getConfig().getOptions().traceSymbol(*R)) ||
      LinkModule.getPrinter()->traceDynamicLinking())
    getConfig().raise(Diag::create_plt_entry) << R->getNameData();
}

/// getSymbolShndx - this function is called after layout()
std::pair<uint16_t, uint32_t>
GNULDBackend::getSymbolShndx(LDSymbol *Symbol) const {
  if (Symbol->getResolveInfo()->isAbsolute())
    return {llvm::ELF::SHN_ABS, 0};
  if (Symbol->getResolveInfo()->isCommon() && !Symbol->hasFragRef())
    return {llvm::ELF::SHN_COMMON, 0};
  if (Symbol->getResolveInfo()->isUndef() || Symbol->isDyn())
    return {llvm::ELF::SHN_UNDEF, 0};

  ELFSection *SectionInfo = getSectionInfo(Symbol);
  if (SectionInfo) {
    if (getSectionIdx(SectionInfo) == -1)
      return {llvm::ELF::SHN_ABS, 0};
    uint64_t index = SectionInfo->getIndex();
    if (index >= llvm::ELF::SHN_LORESERVE)
      return {llvm::ELF::SHN_XINDEX, index};
    return {index, 0};
  }

  if (Symbol->getResolveInfo()->isDefine() && !Symbol->hasFragRef())
    return {llvm::ELF::SHN_ABS, 0};

  ELFSection *Section = Symbol->getFragRef()->getFragment()->getOwningSection();
  if (Section->getOutputSection())
    Section = Section->getOutputSection()->getSection();

  if (getSectionIdx(Section) == -1)
    return {llvm::ELF::SHN_ABS, 0};
  uint64_t index = Section->getIndex();
  if (index >= llvm::ELF::SHN_LORESERVE)
    return {llvm::ELF::SHN_XINDEX, index};
  return {index, 0};
}

ELFSection *GNULDBackend::getSectionInfo(LDSymbol *Symbol) const {
  auto SymToSection = SymbolToSection.find(Symbol);
  if (SymToSection == SymbolToSection.end())
    return nullptr;
  return SymToSection->second;
}

void GNULDBackend::addSectionInfo(LDSymbol *Symbol, ELFSection *Section) {
  SymbolToSection[Symbol] = Section;
}

int64_t GNULDBackend::getSectionIdx(ELFSection *S) const {
  auto entry = OutputSectionMap.find(S);
  if (entry == OutputSectionMap.end())
    return -1;
  return entry->second->getIndex();
}

/// getSymbolIdx - called by emitRelocation to get the output symbol table index
size_t GNULDBackend::getSymbolIdx(LDSymbol *Symbol, bool IgnoreUnknown) const {
  // TODO: IgnoreUnknown was added as a kludge before QTOOL-102747 is resolved.
  // Given that this function dereferenced the past the end iterator, this error
  // probably never legitimately occurs and the error can be replaced with an
  // assertion. However, the callers that pass IgnoreUnknown = true should first
  // figure that the symbol is invalid and do not try to get its index.
  auto Entry = SymIndexMap.find(Symbol);
  if (Entry == SymIndexMap.end()) {
    if (!IgnoreUnknown)
      getConfig().raise(Diag::symbol_not_found) << Symbol->getNameData();
    return 0;
  }
  return Entry->second;
}

/// getDynSymbolIdx - get the symbol index of output dynamic symbol table
size_t GNULDBackend::getDynSymbolIdx(LDSymbol *Symbol) const {
  auto Entry = DynSymIndexMap.find(Symbol);
  if (Entry == DynSymIndexMap.end()) {
    getConfig().raise(Diag::symbol_not_found) << Symbol->getNameData();
    return 0;
  }
  return Entry->second;
}

/// allocateCommonSymbols - allocate common symbols in the corresponding
/// sections. This is executed at pre-layout stage.
bool GNULDBackend::allocateCommonSymbols() {
  if (LinkModule.getCommonSymbols().empty())
    return true;

  for (auto &com_sym : LinkModule.getCommonSymbols()) {
    // For common symbols, symbol values holds the alignment.
    ELFSection *Section = LinkModule.createCommonELFSection(
        std::string("COMMON.") + com_sym->getNameData(), com_sym->getValue(),
        com_sym->getResolvedOrigin());
    Fragment *Frag = make<FillFragment>(
        getModule(), 0x0, com_sym->getOutputSymbol()->getSize(), Section,
        com_sym->getOutputSymbol()->getValue());
    Section->addFragmentAndUpdateSize(Frag);
    com_sym->getOutputSymbol()->setFragmentRef(make<FragmentRef>(*Frag, 0));
  }
  return true;
}

/// readRelocation - read ELF32_Rel entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf32_Rel &Rel,
                                  Relocation::Type &Type, uint32_t &SymbolIndex,
                                  uint32_t &Offset) const {
  uint32_t RInfo = 0x0;
  Offset = Rel.r_offset;
  RInfo = Rel.r_info;
  // FIXME: Why cast to unsigned char? type is uint32 value!
  Type = static_cast<unsigned char>(RInfo);
  SymbolIndex = (RInfo >> 8);
  return true;
}

/// readRelocation - read ELF32_Rela entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf32_Rela &Rel,
                                  Relocation::Type &Type, uint32_t &SymbolIndex,
                                  uint32_t &Offset, int32_t &Addend) const {
  uint32_t RInfo = 0x0;
  Offset = Rel.r_offset;
  RInfo = Rel.r_info;
  Addend = Rel.r_addend;

  // FIXME: Why cast to unsigned char? type is uint32 value!
  Type = static_cast<unsigned char>(RInfo);
  SymbolIndex = (RInfo >> 8);
  return true;
}

/// readRelocation - read ELF64_Rel entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf64_Rel &Rel,
                                  Relocation::Type &Type, uint32_t &SymbolIndex,
                                  uint64_t &Offset) const {
  uint64_t RInfo = 0x0;
  Offset = Rel.r_offset;
  RInfo = Rel.r_info;

  Type = static_cast<uint32_t>(RInfo);
  SymbolIndex = (RInfo >> 32);
  return true;
}

/// readRel - read ELF64_Rela entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf64_Rela &Rel,
                                  Relocation::Type &Type, uint32_t &SymbolIndex,
                                  uint64_t &Offset, int64_t &Addend) const {
  uint64_t RInfo = 0x0;
  Offset = Rel.r_offset;
  RInfo = Rel.r_info;
  Addend = Rel.r_addend;

  Type = static_cast<uint32_t>(RInfo);
  SymbolIndex = (RInfo >> 32);
  return true;
}

// As these are considerably long functions, lets separate them into multiple
// files so that functionality is easily distinguished.
#include "CreateProgramHeaders.hpp"
#include "CreateScriptProgramHeaders.hpp"

void GNULDBackend::changeSymbolsFromAbsoluteToGlobal(OutputSectionEntry *Out) {
  eld::RegisterTimer T("Change Symbol to Global", "Setup Output Section Offset",
                       getConfig().getOptions().printTimingStats());
  for (OutputSectionEntry::iterator in = Out->begin(), InEnd = Out->end();
       in != InEnd; ++in) {
    for (auto *Assign : (*in)->getSymbolAssignmentsRange()) {
      LDSymbol *Symbol = Assign->getSymbol();
      if (Symbol && Symbol->getResolveInfo()->isAbsolute()) {
        Symbol->getResolveInfo()->setBinding(ResolveInfo::Global);
        addSectionInfo(Symbol, (*Out).getSection());
      }
    }
  }
}

static void checkFragOffset(const Fragment *F, DiagnosticEngine *DiagEngine) {
  if (!F->hasOffset()) {
    auto *I = F->getOwningSection()->getMatchedLinkerScriptRule();
    std::string RuleStr;
    if (I) {
      llvm::raw_string_ostream S(RuleStr);
      if (const auto *Desc = I->getInputDesc())
        Desc->dumpMap(S, false, false);
    }
    if (F->getOwningSection()->isDiscard()) {
      DiagEngine->raise(Diag::offset_not_assigned)
          << F->getOwningSection()->getName() << "Discarded"
          << F->getOwningSection()->getInputFile()->getInput()->decoratedPath();
    } else if (!I)
      DiagEngine->raise(Diag::offset_not_assigned)
          << F->getOwningSection()->getName()
          << F->getOutputELFSection()->getName()
          << F->getOwningSection()->getInputFile()->getInput()->decoratedPath();
    else
      DiagEngine->raise(Diag::offset_not_assigned_with_rule)
          << F->getOwningSection()->getName()
          << F->getOwningSection()->getInputFile()->getInput()->decoratedPath()
          << RuleStr << F->getOutputELFSection()->getName();
  }
}

// Study this function! Use this function to emit diagnostics of
// getOffset(config().getDiagEngine()).
void GNULDBackend::evaluateAssignments(OutputSectionEntry *Out) {

  eld::RegisterTimer T("Evaluate Expressions", "Establish Layout",
                       getConfig().getOptions().printTimingStats());

  ELFSection *OutSection = Out->getSection();
  ScopedScriptEvalOutputSection Scope(LinkModule.getScript(), OutSection);

  LDSymbol *DotSymbol = LinkModule.getDotSymbol();

  // Initial dot symbol value.
  DotSymbol->setValue(OutSection->getAddr());
  LDSymbol::ValueType InitialDotValue = OutSection->getAddr();

  if (LinkModule.getPrinter()->traceAssignments())
    getConfig().raise(Diag::trace_output_section_addr)
        << (Out->getName().empty() ? "<nullptr>" : Out->getName())
        << utility::toHex(static_cast<uint64_t>(OutSection->getAddr()))
        << utility::toHex(static_cast<uint64_t>(OutSection->getPAddr()));

  uint64_t Offset = 0;

  // Clear all the fill maps.
  if (PaddingMap.find(OutSection) != PaddingMap.end())
    PaddingMap[OutSection].clear();

  PaddingT padding;

  Expression *FillExpression = Out->getEpilog().getFillExp();
  if (FillExpression)
    FillExpression->evaluateAndRaiseError();

  padding.Exp = FillExpression;

  bool HasAssignmentsOrFragments = false;

  // Create empty entry
  if (OutputSectionToFrags.find(Out) == OutputSectionToFrags.end())
    OutputSectionToFrags[Out];

  auto &OutputSectionFragVector = OutputSectionToFrags[Out];
  OutputSectionFragVector.clear();

  for (OutputSectionEntry::iterator in = Out->begin(), InEnd = Out->end();
       in != InEnd; ++in) {

    RuleContainer *CurRule = (*in);
    ELFSection *InSection = CurRule->getSection();
    // Evaluate all assignments at the beginning of input section.
    for (auto *assign : (*in)->getSymbolAssignmentsRange()) {
      if (shouldskipAssert(assign))
        continue;
      // We do not need to evaluate PROVIDE expressions for PROVIDE
      if (assign->isProvideOrProvideHidden() && !isProvideSymBeingUsed(assign))
        continue;
      if (padding.StartOffset == -1)
        padding.StartOffset = Offset;
      uint64_t PreviousDotValue = DotSymbol->getValue();
      assign->assign(LinkModule, getConfig(), OutSection);
      Offset = DotSymbol->getValue() - OutSection->getAddr();
      // Check for backward movement of dot symbol in the current output section
      if ((DotSymbol->getValue() < PreviousDotValue) &&
          getConfig().showBadDotAssignmentWarnings()) {
        std::string ExpressionStr;
        llvm::raw_string_ostream SS(ExpressionStr);
        assign->dumpMap(SS, false, false);
        getConfig().raise(Diag::warn_dot_value_backward_movement)
            << OutSection->getName() << SS.str();
      }
      if (!OutSection->hasNoFragments())
        OutSection->setSize(Offset);
      HasAssignmentsOrFragments = true;
      if (assign->getExpression()->getType() == Expression::FILL) {
        if (padding.StartOffset != -1 && (Offset - padding.StartOffset)) {
          padding.EndOffset = Offset;
          PaddingMap[OutSection].push_back(padding);
        }
        padding.StartOffset = Offset;
        padding.EndOffset = -1;
        padding.Exp = assign->getExpression();
        FillExpression = padding.Exp;
      }
    }
    if (padding.StartOffset != -1 && (Offset - padding.StartOffset)) {
      padding.EndOffset = Offset;
      PaddingMap[OutSection].push_back(padding);
      padding.Exp = FillExpression;
      padding.StartOffset = -1;
      padding.EndOffset = -1;
    }
    if (FillExpression) {
      FillExpression->evaluateAndRaiseError();
    }
    typedef llvm::SmallVectorImpl<Fragment *>::iterator FragIter;
    FragIter Begin, End;
    Begin = InSection->getFragmentList().begin();
    End = InSection->getFragmentList().end();
    OutputSectionFragVector.insert(OutputSectionFragVector.end(), Begin, End);
    InSection->setOffset(Offset);
    while (Begin != End) {
      Fragment *F = *Begin;
      if (F->isNull()) {
        ++Begin;
        continue;
      }
      auto OwningSection = F->getOwningSection();
      if (OwningSection->isFixedAddr())
        Offset = Offset + (OwningSection->getAddr() - DotSymbol->getValue());
      HasAssignmentsOrFragments = true;
      F->setOffset(Offset);
      checkFragOffset(F, getConfig().getDiagEngine());
      if (IsSectionTracingRequested &&
          getConfig().getOptions().traceSection(OwningSection)) {
        auto FragOffset = F->getOffset(getConfig().getDiagEngine());
        getConfig().raise(Diag::input_section_info)
            << OwningSection->getDecoratedName(getConfig().getOptions())
            << utility::toHex(static_cast<uint64_t>(
                   F->getOutputELFSection()->getPAddr() + FragOffset))
            << utility::toHex(static_cast<uint64_t>(
                   F->getOutputELFSection()->getAddr() + FragOffset))
            << utility::toHex(FragOffset) << utility::toHex(F->getSize());
      }
      if (FillExpression)
        getModule().setFragmentPaddingValue(F, FillExpression->result());
      Offset = F->getOffset(getConfig().getDiagEngine()) + F->getSize();
      DotSymbol->setValue(OutSection->getAddr() + Offset);
      Offset = DotSymbol->getValue() - OutSection->getAddr();
      ++Begin;
    }
    CurRule->getSection()->setSize(Offset);
    padding.StartOffset = Offset;
  }
  if (HasAssignmentsOrFragments && !OutSection->hasNoFragments())
    OutSection->setSize(Offset);
  if (padding.StartOffset != -1) {
    padding.EndOffset = OutSection->getSize();
    PaddingMap[OutSection].push_back(padding);
  }

  if (OutSection->isAlloc()) {
    if (OutSection->isTBSS())
      DotSymbol->setValue(OutSection->getAddr());
    else
      DotSymbol->setValue(OutSection->getAddr() + OutSection->getSize());
  }

  // Restore dot-value if OutSection is non-alloc section.
  // dot counter (VMA) should not change in a non-alloc section.
  if (!OutSection->isAlloc())
    DotSymbol->setValue(InitialDotValue);

  if (!(LinkModule.getPrinter()->traceAssignments()))
    return;

  getConfig().raise(Diag::output_section_fill)
      << (Out->getName().empty() ? "<nullptr>" : Out->getName()) << "\n";
  if (PaddingMap.find(OutSection) != PaddingMap.end()) {
    auto &fvector = PaddingMap[OutSection];
    for (auto &f : fvector) {
      if (f.Exp)
        f.Exp->dump(llvm::errs(), true);
      getConfig().raise(Diag::padding_map)
          << llvm::utostr(f.StartOffset) << llvm::utostr(f.EndOffset);
    }
  }
}

void GNULDBackend::evaluatePostOutputSectionAssignments(
    OutputSectionEntry *Out) {
  eld::RegisterTimer T("Evaluate Expressions", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  if (LinkModule.getPrinter()->traceAssignments())
    getConfig().raise(Diag::output_section_eval)
        << (Out->getName().empty() ? "<nullptr>" : Out->getName()) << "\n";
  for (auto *assign : Out->getPostOutputSectionAssignmentRange()) {
    // We do not need to evaluate PROVIDE expressions for PROVIDE
    // symbols that are not being used in the link.
    if (assign->isProvideOrProvideHidden() && !isProvideSymBeingUsed(assign))
      continue;
    if (shouldskipAssert(assign)) {
      if (LinkModule.getPrinter()->isVerbose()) {
        std::string ExpressionStr;
        llvm::raw_string_ostream SS(ExpressionStr);
        assign->dumpMap(SS, false, false);
        getConfig().raise(Diag::executing_assert_after_layout_is_complete)
            << SS.str();
      }
      continue;
    }
    assign->assign(LinkModule, getConfig(), nullptr);
  }
}

/// createSegmentsFromLinkerScript - Create program headers mentioned in Linker
/// Script
bool GNULDBackend::createSegmentsFromLinkerScript() {
  eld::RegisterTimer T("Create Segments From PHDRS", "Perform Layout",
                       getConfig().getOptions().printTimingStats());

  LinkerScript &ldscript = LinkModule.getScript();
  LinkerScript::PhdrSpecList::iterator phdr = ldscript.getPhdrList().begin(),
                                       PhdrEnd = ldscript.getPhdrList().end();
  ELFSegment *NoteGNUStackSegment = nullptr;

  for (; phdr != PhdrEnd; ++phdr) {
    uint64_t Flags = 0;
    const PhdrSpec &Spec = (*phdr)->getPhdrSpec();
    if (Expression *FlagExpression = Spec.getFlags()) {
      FlagExpression->evaluateAndRaiseError();
      Flags = FlagExpression->result();
    }
    ELFSegment *segment =
        make<ELFSegment>(Spec.getType(), Flags, Spec.getAtAddress(), &Spec);
    const std::string Name = Spec.getName();
    ScriptSegmentsByName[Name] = segment;
    segment->setName(Name);
    getELFSegmentTable().addSegment(segment);
    // If the linker script requests for a GNU stack segment to be
    // created, the linker should create one by using the properties
    // of the .note.GNU-stack section.
    if (segment->getType() == llvm::ELF::PT_GNU_STACK)
      NoteGNUStackSegment = segment;
  }

  addPhdrsIfNeeded();

  SectionMap::OutputSectionEntryDescList::iterator out,
      OutBegin = ldscript.getSectionMap().getOutputSections().begin(),
      OutEnd = ldscript.getSectionMap().getOutputSections().end();
  OutputSectionEntry *prev = nullptr;
  OutputSectionEntry *cur = nullptr;

  StringList *CurPhdrList = nullptr;
  StringList *PrevPhdrList = nullptr;
  std::vector<OutputSectionEntry *> sections;

  for (out = OutBegin; out != OutEnd; ++out) {
    cur = (*out);

    bool IsCurNoLoad = (cur->getProlog().getType() == OutputSectDesc::NOLOAD);

    if (cur->getSection()->isFixedAddr())
      continue;

    if (cur->getSection() == getPhdr() || cur->getSection() == getEhdr())
      continue;

    // Attach the Note GNU stack segment to the .note.GNU-stack
    // section.
    if (NoteGNUStackSegment && cur->getSection()->isNoteGNUStack()) {
      cur->getSection()->setWantedInOutput(true);
      SegmentsByOutputSection[cur].push_back(NoteGNUStackSegment);
      continue;
    }

    bool IsCurAllocSection =
        (cur->getSection()->getFlags() & llvm::ELF::SHF_ALLOC);
    CurPhdrList = nullptr;

    // All orphan sections that dont have a segment assigned, are assigned to
    // the first segment.
    if (PrevPhdrList && !sections.empty()) {
      for (auto &Sec : sections)
        SegmentsByOutputSection[Sec] = SegmentsByOutputSection[prev];
      sections.clear();
    }

    if (IsCurAllocSection) {
      if (cur->getEpilog().hasPhdrs()) {
        CurPhdrList = cur->getEpilog().getPhdrs();
        ELFSegment *seg = nullptr;
        for (auto *Token : CurPhdrList->getTokenRange()) {
          std::string PhdrName = Token->getName();
          auto iter = ScriptSegmentsByName.find(PhdrName);
          if (llvm::StringRef(PhdrName).lower() == "none") {
            if (!NoneSegment) {
              NoneSegment = make<ELFSegment>(llvm::ELF::PT_NULL);
              NoneSegment->setName("NONE");
            }
            seg = NoneSegment;
          } else if (iter == ScriptSegmentsByName.end()) {
            // This message needs a context because it's also raised.
            // TODO: each phdr name can be associated with a context.
            getConfig().raise(Diag::fatal_segment_not_defined_ldscript)
                << "(layout)" << PhdrName;
            return false;
          } else {
            seg = (*iter).getValue();
          }
          SegmentsByOutputSection[cur].push_back(seg);
        }
      } else if (!IsCurNoLoad) {
        if (prev->getProlog().getType() == OutputSectDesc::NOLOAD)
          getConfig().raise(Diag::warn_section_no_segment) << cur->getName();
        else if (PrevPhdrList) {
          CurPhdrList = PrevPhdrList;
          // Construct a bucket for the current section before copying it.
          SegmentsByOutputSection[cur];
          // Segments for orphan sections need to be set appropriately.
          SegmentsByOutputSection[cur] = SegmentsByOutputSection[prev];
        } else {
          sections.push_back(cur);
        }
      }
    }
    bool CurHasLMA = cur->getProlog().hasLMA();
    // If current section has LMA and previous also has LMA, and both belong to
    // the same segment, error out.
    if (prev && CurPhdrList && PrevPhdrList && prev->getProlog().hasLMA() &&
        CurHasLMA && (PrevPhdrList == CurPhdrList)) {
      std::string PhdrName;
      for (auto *s : CurPhdrList->getTokenRange()) {
        PhdrName += s->getName();
        PhdrName += ",";
      }
      getConfig().raise(Diag::fatal_paddr_ignored)
          << (*out)->getSection()->getName() << PhdrName;
      return false;
    }
    PrevPhdrList = CurPhdrList;
    prev = *(out);
  }
  return false;
}

void GNULDBackend::assignOffsetsToSkippedSections() {
  eld::RegisterTimer T("Assign Offsets to Skipped Sections", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  ELFSection *prev = nullptr;
  uint64_t Offset = 0;
  for (auto &out : LinkModule.getScript().getSectionMap().getOutputSections()) {
    ELFSection *cur = out->getSection();
    if (cur->isNullType()) {
      prev = cur;
      continue;
    }
    if (!cur->hasOffset() && prev) {
      if (prev->isNoBits())
        Offset = prev->getOffset();
      else
        Offset = prev->getOffset() + prev->getSize();
      cur->setOffset(Offset);
    }
  }
}

std::pair<int64_t, ELFSection *>
GNULDBackend::setupSegmentOffset(ELFSegment *Seg, ELFSection *P,
                                 int64_t BeginOffset) {
  eld::RegisterTimer T("Setup Segment Offsets", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  ELFSection *prev = P;
  // If offsets are already assigned, dont change the offsets.
  if (OffsetsAssigned)
    return std::make_pair(BeginOffset, prev);

  if ((Seg->getType() != llvm::ELF::PT_LOAD) &&
      (Seg->getType() != llvm::ELF::PT_NULL))
    return std::make_pair(BeginOffset, prev);

  ELFSection *PrevProgBitsInSegment = nullptr;

  bool IsBeginningOfSection = true;

  // Handle PT_TLS segments. These are pretty special that sections part of
  // PT_TLS segment are already part of a PT_LOAD segment (by design), so we
  // cannot assign offsets again.
  bool IsTLSSegment = (Seg->getType() == llvm::ELF::PT_TLS);

  int64_t Offset = BeginOffset;
  // Sort the sections in the segment. This is to allow decreasing addresses
  // in the same segment and making sure file offset is sane and doesn't
  // become negative.
  Seg->sortSections();

  ELFSegment::iterator IterB = Seg->begin(), IterE = Seg->end(), IterNext;
  auto IsSectionNoLoad = [](const ELFSection *S) -> bool {
    OutputSectionEntry *Sec = S->getOutputSection();
    if (!Sec)
      return false;
    return (Sec->getProlog().getType() == OutputSectDesc::NOLOAD);
  };

  if (getConfig().getOptions().getAllowBssConversion()) {
    std::vector<ELFSection *> NoBitsSections;
    for (; IterB != IterE; ++IterB) {
      OutputSectionEntry *OutSection = (*IterB);
      ELFSection *cur = OutSection->getSection();
      if (cur->hasOffset() || !cur->getSize() || IsSectionNoLoad(cur))
        continue;
      IterNext = IterB + 1;
      ELFSection *next = nullptr;
      if (IterNext != IterE)
        next = (*IterNext)->getSection();
      if (cur->isNoBits() && !cur->isTLS()) {
        NoBitsSections.push_back(cur);
        if (next && !next->isNoBits()) {
          // reset all nobits sections to section type PROGBITS
          for (auto &S : NoBitsSections) {
            getConfig().raise(Diag::promoting_bss_to_progbits)
                << S->getName() << getSectionTypeName(S->getType())
                << getSectionTypeName(next->getType()) << next->getName();
            S->setType(llvm::ELF::SHT_PROGBITS);
          }
          NoBitsSections.clear();
        } // next
      } // NoBits/TLS check
    } // Iterate over all sections
  } // Check and allow BSS conversion

  IterB = Seg->begin(), IterE = Seg->end();
  for (; IterB != IterE; ++IterB) {
    OutputSectionEntry *OutSection = (*IterB);
    ELFSection *cur = OutSection->getSection();
    if (cur->hasOffset()) {
      // This can only happen for multiple sections when they
      // get loaded in multiple segments.
      if (Offset < (int64_t)(cur->getOffset() + cur->getSize()))
        prev = cur;
      continue;
    }
    if (!cur->isWanted()) {
      cur->setOffset(Offset);
      continue;
    }
    if (prev) {
      bool IsPrevTBSS = prev->isTBSS();
      // If the linker has not seen a PROGBITS section in the segment
      // treat the new section as though its the start of the segment
      if (IsPrevTBSS && !PrevProgBitsInSegment)
        IsBeginningOfSection = true;
      if (IsPrevTBSS && PrevProgBitsInSegment &&
          (cur->getType() != llvm::ELF::SHT_NOBITS))
        Offset = PrevProgBitsInSegment->getOffset() +
                 (cur->getAddr() - PrevProgBitsInSegment->getAddr());
      else if (IsSectionNoLoad(prev)) {
        if (cur->isNoBits())
          Offset = prev->getOffset();
        else if (PrevProgBitsInSegment)
          Offset = PrevProgBitsInSegment->getOffset() +
                   (cur->getAddr() - PrevProgBitsInSegment->getAddr());
        else // PROGBITS
          Offset =
              prev->getOffset() + (cur->getAddr() - Seg->front()->getAddr());
      } else if (prev->isNoBits()) {
        Offset = prev->getOffset();
      } else if ((IsBeginningOfSection) ||
                 (cur->getAddr() <= prev->getAddr()) || (cur->isNoBits()))
        Offset = prev->getOffset() + prev->getSize();
      else
        Offset = prev->getOffset() + (cur->getAddr() - prev->getAddr());
    }
    if (!cur->isNoBits())
      PrevProgBitsInSegment = cur;
    if (!cur->isBSS()) {
      if (!OutSection->getProlog().hasVMA())
        alignAddress((uint64_t &)Offset, cur->getAddrAlign());
    }
    if (IsBeginningOfSection && !IsTLSSegment) {
      int64_t SegMaxAlign = Seg->getMaxSectionAlign();
      int64_t SegAlign = Seg->getAlign();
      SegAlign = SegMaxAlign > SegAlign ? SegMaxAlign : SegAlign;
      int64_t new_offset = alignToELFSpec(cur->getAddr(), Offset, SegAlign);
      // Check for signed integer overflow, as the address is unsigned.
      if ((cur->getAddr() > (uint64_t)Offset) && (new_offset > SegAlign) &&
          ((uint64_t)new_offset > cur->getAddr()))
        Offset = cur->getAddr();
      else
        Offset = new_offset;
      IsBeginningOfSection = false;
      BeginOffset = Offset;
    }
    cur->setOffset(Offset);
    if (IsSectionTracingRequested && getConfig().getOptions().traceSection(cur))
      getConfig().raise(Diag::section_info)
          << cur->getDecoratedName(getConfig().getOptions())
          << utility::toHex(static_cast<uint64_t>(cur->getPAddr()))
          << utility::toHex(static_cast<uint64_t>(cur->getAddr()))
          << utility::toHex(static_cast<uint64_t>(Offset)) << Seg->getName()
          << Seg->getType();

    prev = cur;
  }
  return std::make_pair(BeginOffset, IsTLSSegment ? P : prev);
}

bool GNULDBackend::setupSegment(ELFSegment *E) {
  uint64_t lower = ULLONG_MAX;
  uint64_t upper = 0;
  uint64_t lower_offset = ULLONG_MAX;
  uint64_t upper_offset = 0;
  uint64_t SegAlign = E->getAlign();
  bool CanMergePrevious = true;

  eld::RegisterTimer T("Setup Segment", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  for (auto &O : *E) {
    bool IsCurSectionNoLoad =
        (O->getProlog().getType() == OutputSectDesc::NOLOAD);
    // If the section is not bss and the size is more than 0
    ELFSection *cur = O->getSection();
    bool IsTLS = cur->isTLS();
    bool IsCurBSS = cur->isNoBits() || IsCurSectionNoLoad;

    // Skip .tbss for PT_LOAD and GNU_RELRO as it is not really a section.
    if ((IsTLS && IsCurBSS) && (E->getType() == llvm::ELF::PT_LOAD ||
                                E->getType() == llvm::ELF::PT_GNU_RELRO))
      continue;

    // Dont count empty sections.
    if (!cur->getSize())
      continue;

    // For PT_TLS, .tbss is SHT_NOBITS and its sh_offset is inherited from
    // a preceding non-NOBITS section (it occupies no file space).  Exclude
    // .tbss from all file-offset tracking so it doesn't corrupt lower_offset
    // or upper_offset.  Memory-size tracking (lower/upper) is still needed.
    bool IsTBSS = IsTLS && IsCurBSS;
    if (IsTBSS && E->getType() == llvm::ELF::PT_TLS) {
      // Only update memory bounds; skip file-offset tracking below.
      if (cur->getAddr() < lower)
        lower = cur->getAddr();
      if ((cur->getAddr() + cur->getSize()) > upper)
        upper = cur->getAddr() + cur->getSize();
      continue;
    }

    // All PT_LOAD segments should be compliant to ELF standard.
    bool IsELFCompliant =
        (E->getType() == llvm::ELF::PT_LOAD) &&
        ((cur->getOffset() % SegAlign) == (cur->getAddr() % SegAlign));

    if (CanMergePrevious && (cur->getSize() || cur->isWanted()) &&
        IsELFCompliant) {
      E->setOffset(cur->getOffset());
      E->setVaddr(cur->getAddr());
      E->setPaddr(cur->getPAddr());
      CanMergePrevious = false;
      lower = cur->getAddr();
      upper = cur->getAddr() + cur->getSize();
      lower_offset = cur->getOffset();
      if (!IsCurBSS)
        upper_offset = cur->getOffset() + cur->getSize();
      else
        upper_offset = cur->getOffset();
    }

    if (cur->getAddr() < lower)
      lower = cur->getAddr();
    if (cur->getOffset() < lower_offset)
      lower_offset = cur->getOffset();

    if ((cur->getAddr() + cur->getSize()) > upper)
      upper = cur->getAddr() + cur->getSize();

    if (!IsCurBSS && (cur->getOffset() + cur->getSize()) > upper_offset)
      upper_offset = cur->getOffset() + cur->getSize();
    else if (IsCurBSS && cur->getOffset() > upper_offset)
      upper_offset = cur->getOffset();
  }
  size_t filesz = 0;
  size_t memsz = 0;
  if (lower_offset != ULLONG_MAX)
    filesz = upper_offset - lower_offset;
  if (lower != ULLONG_MAX)
    memsz = upper - lower;
  E->setFilesz(filesz);
  E->setMemsz(memsz);

  if (E->getType() != llvm::ELF::PT_LOAD && !filesz && !memsz) {
    E->setVaddr(0);
    E->setPaddr(0);
  }
  return true;
}

void GNULDBackend::clearSegmentOffset(ELFSegment *S) {
  eld::RegisterTimer T("Clear Segment Offsets", "Evaluate Expressions",
                       getConfig().getOptions().printTimingStats());
  if (OffsetsAssigned)
    return;
  for (auto &OS : S->getSections())
    OS->getSection()->setNoOffset();
}

/// setupProgramHdrs - set up the attributes of segments as per PHDRS
bool GNULDBackend::setupProgramHdrs() {
  {
    eld::RegisterTimer X("Setup Program Headers", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    int64_t SegmentOffset = 0;
    // update segment info
    for (auto *Seg : getELFSegmentTable().getSegmentRange()) {

      // bypass if there is no section in this segment (e.g., PT_GNU_STACK)
      if (Seg->size() == 0) {
        if (Seg->getType() == llvm::ELF::PT_LOAD)
          Seg->setOffset(SegmentOffset);
        continue;
      }

      ELFSection *FirstSec = Seg->front();
      // An empty section in PT_TLS can sit at an unrelated address. Start the
      // segment at the first section with content, which is where
      // setupSegment starts measuring.
      if (Seg->getType() == llvm::ELF::PT_TLS) {
        for (auto *OS : Seg->getSections()) {
          if (OS->getSection()->getSize()) {
            FirstSec = OS->getSection();
            break;
          }
        }
      }
      Seg->setOffset(FirstSec->getOffset());
      Seg->setVaddr(FirstSec->getAddr());
      Seg->setPaddr(FirstSec->getPAddr());

      SegmentOffset = FirstSec->getOffset();

      if (!setupSegment(Seg))
        return false;

      SegmentOffset += Seg->getFilesz();
    }
  }

  // Setup the TLS parameters.
  {
    eld::RegisterTimer X("Setup TLS parameters", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    std::vector<ELFSegment *> tls_segs =
        getELFSegmentTable().getSegments(llvm::ELF::PT_TLS);
    if (!tls_segs.size())
      return true;
    // The TLS template size is the memory span covered by all PT_TLS
    // segments, i.e. from the lowest segment vaddr to the highest
    // (vaddr + memsz). This must include any alignment padding *between*
    // segments (e.g. between .tdata and an over-aligned .tbss placed in a
    // separate PT_TLS segment). Simply summing each segment's memsz would
    // drop that inter-segment padding and produce a TLS template size that
    // disagrees with the runtime thread-pointer setup, corrupting every
    // TP-relative (TPREL) relocation.
    uint64_t lo = std::numeric_limits<uint64_t>::max();
    uint64_t hi = 0;
    for (auto &seg : tls_segs) {
      if (seg->getMemsz() == 0)
        continue;
      lo = std::min(lo, seg->getVaddr());
      hi = std::max(hi, seg->getVaddr() + seg->getMemsz());
    }
    setTLSTemplateSize(hi > lo ? hi - lo : 0);
  }
  return true;
}

/// getSegmentFlag - give a section flag and return the corresponding segment
/// flag
uint32_t GNULDBackend::getSegmentFlag(const uint32_t SectionFlag) {
  uint32_t Flag = 0x0;
  if ((SectionFlag & llvm::ELF::SHF_ALLOC) != 0x0)
    Flag |= llvm::ELF::PF_R;
  if ((SectionFlag & llvm::ELF::SHF_WRITE) != 0x0)
    Flag |= llvm::ELF::PF_W;
  if ((SectionFlag & llvm::ELF::SHF_EXECINSTR) != 0x0)
    Flag |= llvm::ELF::PF_X;
  if (getConfig().getOptions().hasExecuteOnlySegments() &&
      (Flag & llvm::ELF::PF_X))
    Flag &= ~llvm::ELF::PF_R;
  return Flag;
}

/// setOutputSectionOffset - helper function to set output sections' offset.
bool GNULDBackend::setOutputSectionOffset() {
  LinkerScript &script = LinkModule.getScript();
  uint64_t Offset = 0x0;
  ELFSection *prev = nullptr;
  SectionMap::OutputSectionEntryDescList::iterator out, OutBegin, OutEnd;
  out = OutBegin = script.getSectionMap().getOutputSections().begin();
  OutEnd = script.getSectionMap().getOutputSections().end();

  uint64_t one_ehdr_size = 0;

  eld::RegisterTimer T("Setup Output Section Offset", "Establish Layout",
                       getConfig().getOptions().printTimingStats());

  if (getConfig().getTargetOptions().is32Bits())
    one_ehdr_size = sizeof(llvm::ELF::Elf32_Ehdr);
  else
    one_ehdr_size = sizeof(llvm::ELF::Elf64_Ehdr);

  // Set initial dot symbol value.
  LDSymbol *DotSymbol = LinkModule.getNamePool().findSymbol(".");

  evaluateBeforeSectionsAssignments();
  while (out != OutEnd) {
    ELFSection *cur = (*out)->getSection();

    bool IsCurAlloc = cur->isAlloc();

    // Initialize value of dot symbol. For partial linking there is no real VMA.
    DotSymbol->setValue(0);

    // Ignore Null sections and non allocatable sections
    if ((cur->isNullKind()) && (prev == nullptr)) {
      Offset = one_ehdr_size;
      cur->setOffset(one_ehdr_size);
    }
    evaluateAssignments(*out);
    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    if (prev) {
      if (prev->isNoBits())
        Offset = prev->getOffset();
      else
        Offset = prev->getOffset() + prev->getSize();
    }
    if (!cur->isNoBits())
      alignAddress(Offset, cur->getAddrAlign());
    cur->setOffset(Offset);
    if (IsCurAlloc && cur->getSize())
      changeSymbolsFromAbsoluteToGlobal(*out);
    prev = cur;
    evaluatePostOutputSectionAssignments(*out);
    ++out;
  }
  return true;
}

void GNULDBackend::checkCrossReferencesHelper(InputFile *Input) {
  ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(Input);
  if (!ObjFile)
    return;
  for (auto &rs : ObjFile->getRelocationSections()) {
    if (rs->isIgnore())
      continue;
    if (rs->isDiscard())
      continue;

    for (auto &relocation : rs->getLink()->getRelocations()) {
      // bypass the reloc if the symbol is in the discarded input section
      ResolveInfo *Info = relocation->getSymInfo();

      if (!Info->getOutputSymbol()->hasFragRef() &&
          ResolveInfo::Section == Info->getType() &&
          ResolveInfo::Undefined == Info->getDesc())
        continue;

      ELFSection *target_sect =
          relocation->getTargetRef()->getFragment()->getOwningSection();
      // bypass the reloc if the section where it sits will be discarded.
      if (target_sect->isIgnore())
        continue;

      if (target_sect->isDiscard())
        continue;

      // Symbols ignored should not be looked into.
      if (Info->getOutputSymbol()->shouldIgnore())
        continue;

      // scan relocation
      getRelocator()->checkCrossReferences(*relocation, *Input, *target_sect);
    } // for all relocations
  } // for all relocation section
}

bool GNULDBackend::checkCrossReferences() {
  eld::RegisterTimer T("Evaluate NOCROSSREFS", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  if (getConfig().getOptions().getNumThreads() <= 1 ||
      !getConfig().isCheckCrossRefsMultiThreaded()) {
    if (LinkModule.getPrinter()->traceThreads())
      getConfig().raise(Diag::threads_disabled) << "CheckCrossRefs";
    for (auto &input : LinkModule.getObjectList()) {
      checkCrossReferencesHelper(input);
    }
  } else {
    if (LinkModule.getPrinter()->traceThreads())
      getConfig().raise(Diag::threads_enabled)
          << "CheckCrossRefs" << getConfig().getOptions().getNumThreads();
    eld::plugin::ThreadPool *Pool = LinkModule.getThreadPool();
    for (auto &input : LinkModule.getObjectList()) {
      Pool->run([this, input] { checkCrossReferencesHelper(input); });
    }
    Pool->wait();
  }
  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }
  return true;
}

// True if a section is bound only to non-PT_LOAD segments. A section with no
// phdr binding stays in the default PT_LOAD, so it is loadable.
static bool isInNonLoadSegment(const OutputSectionEntry *Sec,
                               LinkerScript &Script) {
  if (Sec->getSection()->isNullKind())
    return true;
  if (!Sec->getEpilog().hasPhdrs())
    return false;
  bool SawPhdr = false;
  for (const StrToken *Tok : Sec->getEpilog().getPhdrs()->getTokenRange()) {
    uint32_t Type = llvm::ELF::PT_NULL;
    for (const auto *Phdr : Script.getPhdrList())
      if (Phdr->getPhdrSpec().getName() == Tok->getName()) {
        Type = Phdr->getPhdrSpec().getType();
        break;
      }
    if (Type == llvm::ELF::PT_LOAD)
      return false;
    SawPhdr = true;
  }
  return SawPhdr;
}

/// placeOutputSections - place output sections based on SectionMap
bool GNULDBackend::placeOutputSections() {
  typedef std::vector<ELFSection *> Orphans;
  bool IsPartialLink = getConfig().isLinkPartial();
  Orphans orphans;
  bool IsError = false;
  LinkerScript &script = LinkModule.getScript();
  SectionMap &SectionMap = script.getSectionMap();
  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  {
    eld::RegisterTimer T("Select Sections Needed in Output",
                         "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (auto &elem : LinkModule) {
      bool wanted = false;
      if (elem->isDiscard() || elem->isIgnore()) {
        if (IsSectionTracingRequested &&
            getConfig().getOptions().traceSection(elem))
          getConfig().raise(Diag::discarded_section_info)
              << elem->getDecoratedName(getConfig().getOptions());
        continue;
      }

      switch ((elem)->getKind()) {
      // take nullptr and StackNote directly
      case LinkerSectionKind::Null:
      case LinkerSectionKind::StackNote:
        wanted = true;
        break;
      // ignore if section size is 0
      case LinkerSectionKind::EhFrame:
        if ((elem)->getSize() || getConfig().isLinkPartial())
          wanted = true;
        break;
      case LinkerSectionKind::Relocation:
        if (elem->getSize() ||
            ((elem)->hasRelocData() && getConfig().isLinkPartial()))
          wanted = true;
        break;
      case LinkerSectionKind::Common:
      case LinkerSectionKind::DynamicRelocation:
      case LinkerSectionKind::Internal:
        if (elem->getSize())
          wanted = true;
        break;
      case LinkerSectionKind::Regular:
      case LinkerSectionKind::Target:
      case LinkerSectionKind::MetaData:
      case LinkerSectionKind::Debug:
      case LinkerSectionKind::GCCExceptTable:
      case LinkerSectionKind::Note:
      case LinkerSectionKind::EhFrameHdr:
      case LinkerSectionKind::MergeStr:
      case LinkerSectionKind::NamePool:
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      case LinkerSectionKind::SymbolVersion:
#endif
        // Place the section in the proper place as per the section permissions.
        if ((elem->getSize() || string::isValidCIdentifier(elem->getName())) ||
            ((elem->hasSectionData() || elem->isWanted()) &&
             getConfig().isLinkPartial()))
          wanted = true;
        break;
      case LinkerSectionKind::Group:
        if (getConfig().isLinkPartial()) {
          wanted = true;
        }
        break;
      case LinkerSectionKind::Timing:
        if (elem->getSize() || elem->hasSectionData())
          wanted = true;
        break;
      case LinkerSectionKind::Version:
        if ((elem)->hasSectionData() || elem->getSize()) {
          wanted = true;
          getConfig().raise(Diag::warn_unsupported_symbolic_versioning)
              << (elem)->getName();
        }
        break;
      case LinkerSectionKind::GNUProperty:
        break;
      default:
        if ((elem)->getSize())
          getConfig().raise(Diag::err_unsupported_section)
              << (elem)->getName() << static_cast<unsigned>((elem)->getKind());
        break;
      } // end of switch

      if (getConfig().isLinkPartial() && (wanted || (elem)->isWanted()))
        (elem)->setWanted(wanted);

      // If the section is not really needed, because of its size constraint,
      // let
      // the orphan section deal with it.
      if (!wanted && elem->isWanted()) {
        if (!isNonDymSymbolStringTableSection(elem))
          IsError |= handleOrphanSection(elem);
        orphans.push_back(elem);
      }

      OutputSectionEntry *UnwantedSection = elem->getOutputSection();
      if (UnwantedSection && !UnwantedSection->hasOrder())
        UnwantedSection->setOrder(getSectionOrder(*elem));

      if (wanted) {
        SectionMap::OutputSectionEntryDescList::iterator out, OutBegin, OutEnd,
            OutMatched;
        OutBegin = SectionMap.begin();
        OutEnd = SectionMap.end();
        OutMatched = SectionMap.end();
        if (!getConfig().getOptions().shouldEmitUniqueOutputSections()) {
          for (out = OutBegin; out != OutEnd; ++out) {
            bool matched = false;
            if ((elem)->getName().compare((*out)->getName()) == 0) {
              switch ((*out)->getProlog().getConstraint()) {
              case OutputSectDesc::NO_CONSTRAINT:
                matched = true;
                break;
              case OutputSectDesc::ONLY_IF_RO:
                matched = !elem->isWritable();
                break;
              case OutputSectDesc::ONLY_IF_RW:
                matched = elem->isWritable();
                break;
              } // end of switch

              // Must assign orders for all matched output sections but use
              // the first seen to do the work.
              if (matched) {
                if (!elem->isInGroup() || !IsPartialLink) {
                  (*out)->setOrder(getSectionOrder(*elem));
                  if (OutMatched == SectionMap.end())
                    OutMatched = out;
                }
              }
            }
          } // for each output section description
        }

        out = OutMatched;
        if (out != OutEnd) {
          // force output alignment from ldscript if any
          uint64_t out_align = 0x0;
          if ((*out)->getProlog().hasAlign()) {
            (*out)->getProlog().getAlign().evaluateAndRaiseError();
            out_align = (*out)->getProlog().getAlign().result();
            if (out_align > elem->getAddrAlign())
              elem->setAddrAlign(out_align);
          }

          // set up the section
          (*out)->setSection(elem);
          elem->setOutputSection(*out);
          if (elem->hasSectionData()) {
            for (auto &f : elem->getFragmentList())
              f->getOwningSection()->setOutputSection(*out);
          }
        } else {
          SectionMap::mapping pair;
          pair.first = elem->getOutputSection();
          if (pair.first && pair.first->isDiscard())
            (elem)->setKind(LinkerSectionKind::Null);
          else {
            if (!isNonDymSymbolStringTableSection(elem))
              IsError |= handleOrphanSection(elem);
            orphans.push_back(elem);
          }
        }
      }
    } // for each section in Module
  }

  // set up sections in SectionMap but do not exist at all.
  uint32_t Flag = 0x0;
  bool LinkerScriptHasSectionsCommand =
      LinkModule.getScript().getLinkerScriptHasSectionsCommand();
  unsigned int order = 0;
  bool DebugSectionSeen = false;
  OutputSectDesc::Type Type = OutputSectDesc::LOAD;
  {
    eld::RegisterTimer T("Set Section Permissions", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (auto &elem : SectionMap) {
      ELFSection *cur = (elem)->getSection();
      if (cur->isNullKind() || cur->isNoteGNUStack() || cur->isNoteKind()) {
        (elem)->setOrder(getSectionOrder(*cur));
        (elem)->getProlog().setType(Type);
        Flag = cur->getFlags();
      } else if (cur->isDebugKind()) {
        order = getSectionOrder(*cur);
        elem->setOrder(order);
        Flag = cur->getFlags();
        DebugSectionSeen = true;
      } else if (!cur->getFlags() &&
                 (cur->isWanted() || LinkerScriptHasSectionsCommand)) {
        elem->setOrder(order);
        if (!getConfig().isLinkPartial()) {
          if (DebugSectionSeen && !cur->getSize())
            cur->setFlags(Flag);
          llvm::StringRef Name = cur->getName();
          if (Name.starts_with(".debug") || Name.starts_with(".zdebug") ||
              Name.starts_with(".line") || Name.starts_with(".stab")) {
            if (!cur->isIgnore() && !cur->isDiscard())
              cur->setKind(LinkerSectionKind::Debug);
            cur->setType(llvm::ELF::SHT_PROGBITS);
            cur->setFlags(cur->getFlags());
            DebugSectionSeen = true;
            order = getSectionOrder(*cur);
            elem->setOrder(order);
          } else {
            if (!cur->getSize())
              cur->setFlags(llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE);
            if (cur->getKind() != LinkerSectionKind::Target)
              cur->setKind(LinkerSectionKind::Regular);
          }
          if (!cur->getType())
            cur->setType(llvm::ELF::SHT_NOBITS);
          if (!cur->getAddrAlign())
            cur->setAddrAlign(1);
          Flag = cur->getFlags();
        }
      } else {
        Flag = cur->getFlags();
        if (!LinkerScriptHasSectionsCommand) {
          order = getSectionOrder(*cur);
          (elem)->setOrder(order);
        } else {
          order = (elem)->getOrder();
        }
        Type = (elem)->getProlog().getType();
      }
    } // for each output section description
  }

  // sort output section orders if there is no default ldscript
  if (!LinkerScriptHasSectionsCommand) {
    eld::RegisterTimer T("Sort Output Section Order", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    std::stable_sort(
        SectionMap.begin(), SectionMap.end(),
        [](const OutputSectionEntry *LHS, const OutputSectionEntry *RHS) {
          return LHS->getOrder() < RHS->getOrder();
        });
  }

  // place orphan sections
  {
    eld::RegisterTimer T("Place Orphan Sections", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (auto &orphan : orphans) {
      if (LayoutInfo)
        LayoutInfo->recordOrphanSection();
      size_t order = getSectionOrder(*orphan);
      SectionMap::OutputSectionEntryDescList::iterator out, OutBegin, OutEnd;
      OutBegin = SectionMap.begin();
      OutEnd = SectionMap.end();

      if ((orphan)->getKind() == LinkerSectionKind::Null)
        out = SectionMap.insert(OutBegin, orphan);
      else {
        // Orphan placement Doesn't matter so much for partial link steps.
        // Skip the first discard section if any. We cannot skip the discard
        // later
        // though. The value is initialized to -1, to skip the Null section
        // inserted.
        //
        // With a SECTIONS command sectionMap is in declaration order, not
        // rank order, so stopping at the first higher ranked entry can insert
        // the orphan too early. Track the last position it may follow instead.
        //
        // An orphan inherits the segment of the section before it. Keep an
        // alloc orphan out of a non-load segment by preferring the last
        // loadable segment. Fall back to the last fit if there is none (eg
        // NONE segment layouts).
        int NumSections = -1;
        SectionMap::OutputSectionEntryDescList::iterator LastFit = OutEnd,
                                                         LastLoadFit = OutEnd;
        for (out = OutBegin; out != OutEnd; ++out) {
          if (NumSections && (*out)->isDiscard() && (order <= SHO_UNDEFINED))
            break;
          if ((*out)->getOrder() > order) {
            if (!LinkerScriptHasSectionsCommand)
              break;
          } else if (LinkerScriptHasSectionsCommand) {
            LastFit = out;
            if (orphan->isAlloc() &&
                !isInNonLoadSegment(*out, LinkModule.getScript()))
              LastLoadFit = out;
          }
          ++NumSections;
        }
        if (LastLoadFit != OutEnd)
          LastFit = LastLoadFit;
        // lastFit points at the entry to follow; insert after it. No fit
        // (outEnd) means the orphan outranks everything, so insert at front.
        if (LinkerScriptHasSectionsCommand)
          out = (LastFit == OutEnd) ? OutBegin : ++LastFit;
        if (orphan->getOutputSection())
          out = SectionMap.insert(out, orphan->getOutputSection());
        else {
          out = SectionMap.insert(out, orphan);
          if (orphan->hasSectionData()) {
            for (auto &f : orphan->getFragmentList())
              f->getOwningSection()->setOutputSection(*out);
          }
        }
      }
      orphan->setOutputSection(*out);
      (*out)->setOrder(order);
      if (LinkerScriptHasSectionsCommand &&
          (orphan->getFlags() & llvm::ELF::SHF_ALLOC) == llvm::ELF::SHF_ALLOC) {
        SectionMap::OutputSectionEntryDescList::iterator prev = --out;
        SectionMap::OutputSectionEntryDescList::iterator cur = ++out;
        // Move section assignments only if the orphan section and the previous
        // section prior to the orphan section have the same permissions.
        // Behavior seen from GNU.
        if ((out != SectionMap.begin() && ((*cur)->getSection()->getFlags() ==
                                           (*prev)->getSection()->getFlags())))
          (*cur)->movePostOutputSectionAssignments(*prev);
      }
    }
  }
  // Set the right properties for sections.
  {
    eld::RegisterTimer T("Override Output Section Properties",
                         "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (SectionMap::OutputSectionEntryDescList::iterator
             out = SectionMap.begin(),
             OutEnd = SectionMap.end();
         out != OutEnd; ++out) {
      ELFSection *cur = (*out)->getSection();
      uint32_t Type = (*out)->getProlog().getType();
      if (Type == OutputSectDesc::DEFAULT_TYPE)
        (*out)->getProlog().setType(OutputSectDesc::LOAD);
      else if (Type == OutputSectDesc::PROGBITS) {
        if (!cur->isProgBits()) {
          getConfig().raise(Diag::change_section_type)
              << getSectionTypeName(llvm::ELF::SHT_PROGBITS)
              << getSectionTypeName(cur->getType()) << cur->getName();
          cur->setType(llvm::ELF::SHT_PROGBITS);
        }
        (*out)->getProlog().setType(OutputSectDesc::LOAD);
      }
      // If the prolog doesn't have a flag specified, then move on.
      if (!(*out)->getProlog().hasFlag())
        continue;
      uint32_t Flag = (*out)->getProlog().getFlag();
      if (Flag != OutputSectDesc::DEFAULT_PERMISSIONS) {
        uint32_t old_flag = cur->getFlags();
        uint32_t new_flag = Flag | old_flag;
        // If its an empty section, use user specified flag
        // as the default flag.
        if (!cur->getSize())
          new_flag = Flag;
        getConfig().raise(Diag::change_section_perm)
            << ELFSection::getELFPermissionsStr(new_flag)
            << ELFSection::getELFPermissionsStr(old_flag) << cur->getName();
        cur->setFlags(new_flag);
      }
    }
  }

  return !IsError;
}

/// layout - layout method
bool GNULDBackend::layout() {
  bool IsPartialLink = getConfig().isLinkPartial();

  // Place output sections and orphan sections properly.
  if (!placeOutputSections())
    return false;

  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  // Check for any prohibited cross references
  if (LinkModule.getNonRefSections().size()) {
    checkCrossReferences();
    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
  }

  // Clear the section table so that real sections can be inserted properly.
  LinkModule.clearOutputSections();

  // If partial link, we only set offsets, no addresses.
  if (IsPartialLink) {
    if (!setOutputSectionOffset()) {
      LinkModule.setFailure(true);
      return false;
    }
  } else {
    if (!assignMemoryRegions())
      return false;
    relax();
  }
  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  // FIXME: Adding more symbols this late can cause layout issues.
  {
    eld::RegisterTimer T("Define Magic Symbols", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    if (!defineStandardAndSectionMagicSymbols())
      return false;
  }

  // Set up program headers.
  if (!IsPartialLink) {
    if (!setupProgramHdrs()) {
      LinkModule.setFailure(true);
      return false;
    }
  }

  // Insert all sections that are needed in the section table
  {
    eld::RegisterTimer T("Do Post Layout", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    doPostLayout();
  }

  if (LinkModule.getScript().getPhdrsSpecified() &&
      !getConfig().isLinkPartial())
    checkForLinkerScriptPhdrErrors();

  // Check for segment information and emit warnings if any
  verifySegments();

  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  // Create program headers.
  if (!IsPartialLink) {
    if (!isEhdrInLayout() ||
        (getEhdr()->getOutputSection() &&
         !isOutputSectionInLoadSegment(getEhdr()->getOutputSection())))
      StartOffset = getEhdr()->getSize();

    if (!isPhdrInLayout() ||
        (getPhdr()->getOutputSection() &&
         !isOutputSectionInLoadSegment(getPhdr()->getOutputSection())))
      StartOffset += getPhdr()->getSize();

    // Assign Offsets.
    if (!assignOffsets(StartOffset)) {
      LinkModule.setFailure(true);
      return false;
    }
    if (!setupProgramHdrs()) {
      LinkModule.setFailure(true);
      return false;
    }
  }

  // Evaluate all asserts.
  evaluateAsserts();

  return getConfig().getDiagEngine()->diagnose();
}

bool GNULDBackend::convergeLayout() {
  LayoutSnapshot PrevSnap, CurSnap;
  PrevSnap = captureLayoutSnapshot();
  constexpr int MaxIterations = 4;
  DivergenceResult Diverged;
  for (int I = 0; I < MaxIterations; ++I) {
    eld::RegisterTimer T("Assign Address", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    bool HasError = createProgramHdrs();
    if (HasError)
      LinkModule.setFailure(true);
    if (updateTargetSections()) {
      HasError = createProgramHdrs();
      if (HasError)
        LinkModule.setFailure(true);
    }
    CurSnap = captureLayoutSnapshot();
    Diverged = findDivergence(PrevSnap, CurSnap);
    if (!Diverged.OutputSection && !Diverged.Assignment)
      break;
    PrevSnap = std::move(CurSnap);
  }
  if (Diverged.OutputSection) {
    if (const ELFSection *S = Diverged.OutputSection->getSection())
      getConfig().raise(Diag::note_section_address_not_converging)
          << S->getName() << MaxIterations;
  } else if (Diverged.Assignment) {
    const Assignment &A = *Diverged.Assignment;
    getConfig().raise(Diag::note_assignment_value_not_converging)
        << A.getContext() << A.getAsString(true) << MaxIterations;
  }
  if (!getConfig().isLinkPartial()) {
    if (!setupProgramHdrs()) {
      LinkModule.setFailure(true);
      return false;
    }
  }
  return true;
}

GNULDBackend::LayoutSnapshot GNULDBackend::captureLayoutSnapshot() const {
  LayoutSnapshot S;
  const SectionMap &SM = LinkModule.getScript().getSectionMap();
  for (auto It = SM.begin(), End = SM.end(); It != End; ++It) {
    const OutputSectionEntry *O = *It;
    const ELFSection *Sec = O->getSection();
    ASSERT(Sec, "Must not be null!");
    SectionAddrs A;
    A.Vma = Sec->getAddr();
    A.Lma = Sec->getPAddr();
    S.OutSections.insert({O, A});
  }
  captureAssignmentsSnapshot(S);
  return S;
}

static bool shouldSkipAssignForLayoutConv(const Assignment *A) {
  if (A->getType() == Assignment::ASSERT || A->getType() == Assignment::FILL)
    return true;
  if (A->isProvideOrProvideHidden() && !A->isUsed())
    return true;
  return false;
}

void GNULDBackend::captureAssignmentsSnapshot(LayoutSnapshot &S) const {
  for (const Assignment *A : LinkModule.getScript().getAssignments()) {
    if (shouldSkipAssignForLayoutConv(A))
      continue;
    S.AssignmentValues.push_back(A->getValue());
  }
}

const Assignment *
GNULDBackend::findAssignmentDivergence(const LayoutSnapshot &Prev,
                                       const LayoutSnapshot &Cur) const {
  const auto &Assignments = LinkModule.getScript().getAssignments();
  size_t Idx = 0;
  for (const Assignment *A : Assignments) {
    if (shouldSkipAssignForLayoutConv(A))
      continue;
    if (Idx >= Prev.AssignmentValues.size() ||
        Idx >= Cur.AssignmentValues.size() ||
        Prev.AssignmentValues[Idx] != Cur.AssignmentValues[Idx])
      return A;
    ++Idx;
  }
  return nullptr;
}

GNULDBackend::DivergenceResult
GNULDBackend::findDivergence(const LayoutSnapshot &Prev,
                             const LayoutSnapshot &Cur) const {
  DivergenceResult Result;
  const SectionMap &SM = LinkModule.getScript().getSectionMap();
  for (auto It = SM.begin(), End = SM.end(); It != End; ++It) {
    const OutputSectionEntry *O = *It;
    auto PrevIt = Prev.OutSections.find(O);
    auto CurIt = Cur.OutSections.find(O);
    if (PrevIt == Prev.OutSections.end() || CurIt == Cur.OutSections.end()) {
      Result.OutputSection = O;
      break;
    }
    const SectionAddrs &A = PrevIt->second;
    const SectionAddrs &B = CurIt->second;
    if (A.Vma != B.Vma || A.Lma != B.Lma) {
      Result.OutputSection = O;
      break;
    }
  }
  Result.Assignment = findAssignmentDivergence(Prev, Cur);
  return Result;
}

// Create or return an already created relocation output section for partial
// linking.
ELFSection *GNULDBackend::getOutputRelocationSection(ELFSection *S,
                                                     ELFSection *Rs) {
  // Find if there is a relocation section for the Output Section
  auto R = RelocationSectionForOutputSection.find(S);
  if (R == RelocationSectionForOutputSection.end()) {
    std::string OutputName = getOutputRelocSectName(
        std::string(S->getName()), getRelocator()->getRelocSectionType());
    ELFSection *output_sect =
        LinkModule.createOutputSection(OutputName, Rs->getKind(), Rs->getType(),
                                       Rs->getFlags(), Rs->getAddrAlign());
    output_sect->setEntSize(Rs->getEntSize());
    RelocationSectionForOutputSection[S] = output_sect;
    return output_sect;
  }
  return R->second;
}

/// preLayout - Backend can do any needed modification before layout
void GNULDBackend::preLayout() {
  // prelayout target first
  {
    eld::RegisterTimer T("Do Target Pre-Layout", "Pre-Layout",
                         getConfig().getOptions().printTimingStats());
    doPreLayout();
  }

  // To merge input's relocation sections into output's relocation sections.
  //
  // If we are generating relocatables (-r), move input relocation sections
  // to corresponding output relocation sections.
  if (getConfig().isLinkPartial()) {
    eld::RegisterTimer T("Copy Input Relocations to Output", "Perform Layout",
                         getConfig().getOptions().printTimingStats());
    Module::obj_iterator input, InEnd = LinkModule.objEnd();
    for (input = LinkModule.objBegin(); input != InEnd; ++input) {
      ELFObjectFile *ObjFile = llvm::dyn_cast<eld::ELFObjectFile>(*input);
      if (!ObjFile)
        continue;
      for (auto &rs : ObjFile->getRelocationSections()) {

        if (rs->isIgnore())
          continue;
        if (rs->isDiscard())
          continue;

        // get the output relocation ELFSection with name in accordance with
        // linker script rule for the section where relocations are patched
        ELFSection *Section = rs->getLink();
        if (Section->getOutputSection())
          Section = Section->getOutputSection()->getSection();

        ELFSection *output_sect = getOutputRelocationSection(Section, rs);

        // set output relocation section link
        const ELFSection *input_link = rs->getLink();
        assert(nullptr != input_link && "Illegal input relocation section.");

        // get the linked output section
        ELFSection *output_link = nullptr;

        OutputSectionEntry *OutputSection = input_link->getOutputSection();
        if (OutputSection)
          output_link = OutputSection->getSection();
        else
          output_link = LinkModule.getSection(input_link->getName().str());

        rs->setOutputSection(output_sect->getOutputSection());

        assert(nullptr != output_link);

        output_sect->setLink(output_link);

        for (auto &Reloc : rs->getLink()->getRelocations())
          output_sect->addRelocation(Reloc);

        // size output
        if (llvm::ELF::SHT_REL == output_sect->getType())
          output_sect->setSize(output_sect->getRelocationCount() *
                               getRelEntrySize());
        else if (output_sect->isRela())
          output_sect->setSize(output_sect->getRelocationCount() *
                               getRelaEntrySize());
        else {
          getConfig().raise(Diag::unknown_reloc_section_type)
              << output_sect->getType() << output_sect->getName();
        }
      } // end of for each relocation section
    } // end of for each input
  } // end of if
}

/// postLayout - Backend can do any needed modification after layout
bool GNULDBackend::postLayout() {
  eld::RegisterTimer T("Do Post Layout", "Post-Layout",
                       getConfig().getOptions().printTimingStats());
  size_t SectionIdx = 0;
  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  std::vector<ELFSection *> OutputSections;
  for (auto &out : LinkModule.getScript().getSectionMap().getOutputSections()) {
    ELFSection *cur = out->getSection();
    if (cur->isWanted() || cur->getSize() ||
        cur->getKind() == LinkerSectionKind::Null) {
      if (cur->isNullType() && !cur->getName().empty())
        continue;
      if (LayoutInfo)
        LayoutInfo->recordOutputSection();
      OutputSectionMap[cur] = cur;
      LinkModule.addOutputSection(cur);
      cur->setIndex(SectionIdx++);
      if (cur->getSize())
        OutputSections.push_back(cur);
    }
  }
  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  if (!getConfig().getOptions().getDoCheckOverlaps())
    return true;

  // Check for overlapping file offsets. In this case we need to skip any
  // section marked as SHT_NOBITS. These sections don't actually occupy space in
  // the file so Sec->Offset + Sec->Size can overlap with others. If --oformat
  // binary is specified only add SHF_ALLOC sections are added to the output
  // file so we skip any non-allocated sections in that case.
  std::vector<SectionOffset> FileOffs;
  for (ELFSection *Sec : OutputSections) {
    if (!Sec->isNoBits())
      FileOffs.push_back({Sec, Sec->getOffset()});
  }
  checkOverlap("file", FileOffs, false);

  // When linking with -r there is no need to check for overlapping virtual/load
  // addresses since those addresses will only be assigned when the final
  // executable/shared object is created.
  if (getConfig().isLinkPartial())
    return true;

  // Checking for overlapping virtual and load addresses only needs to take
  // into account SHF_ALLOC sections since others will not be loaded.
  // Furthermore, we also need to skip SHF_TLS sections since these will be
  // mapped to other addresses at runtime and can therefore have overlapping
  // ranges in the file.
  std::vector<SectionOffset> vmas;
  for (ELFSection *Sec : OutputSections) {
    if (Sec->getSize() > 0 && (Sec->isAlloc() && !Sec->isTLS())) {
      // Warn if section address is not a multiple of aligment
      // Same behaviour as LLD
      if (Sec->getAddr() % Sec->getAddrAlign() != 0 &&
          getConfig().showLinkerScriptWarnings())
        getConfig().raise(Diag::warn_address_not_aligned)
            << utility::toHex(static_cast<uint64_t>(Sec->getAddr()))
            << Sec->getName() << Sec->getAddrAlign();
      vmas.push_back({Sec, Sec->getAddr()});
    }
  }
  checkOverlap("virtual address", vmas, true);

  // Finally, check that the load addresses don't overlap. This will usually be
  // the same as the virtual addresses but can be different when using a linker
  // script with AT(). Skip SHT_NOBITS sections as they have no physical content
  // in the output file.
  std::vector<SectionOffset> lmas;
  for (ELFSection *Sec : OutputSections) {
    if (Sec->getSize() > 0 && (Sec->isAlloc() && !Sec->isTLS()) &&
        !Sec->isNoBits()) {
      lmas.push_back({Sec, Sec->getPAddr()});
    }
  }
  checkOverlap("load address", lmas, false);
  return true;
}

std::string GNULDBackend::rangeToString(uint64_t Addr, uint64_t Len) {
  return "[0x" + llvm::utohexstr(Addr) + ", 0x" +
         llvm::utohexstr(Addr + Len - 1) + "]";
}
// Check whether sections overlap for a specific address range (file offsets,
// load and virtual addresses).
void GNULDBackend::checkOverlap(llvm::StringRef Name,
                                std::vector<SectionOffset> &Sections,
                                bool IsVirtualAddr) {
  llvm::sort(Sections, [=](const SectionOffset &A, const SectionOffset &B) {
    return A.Offset < B.Offset;
  });

  // Finding overlap is easy given a vector is sorted by start position.
  // If an element starts before the end of the previous element, they overlap.
  for (size_t i = 1, End = Sections.size(); i < End; ++i) {
    SectionOffset a = Sections[i - 1];
    SectionOffset b = Sections[i];
    if (b.Offset >= a.Offset + a.Sec->getSize())
      continue;

    // OVERLAY members intentionally share a VMA; permit that overlap only for
    // sections belonging to the same overlay.
    OutputSectionEntry *A = a.Sec->getOutputSection();
    OutputSectionEntry *B = b.Sec->getOutputSection();
    if (IsVirtualAddr && A && B && A->hasOverlayDesc() &&
        A->getOverlayDesc() == B->getOverlayDesc())
      continue;

    getConfig().raise(Diag::error_section_overlap)
        << a.Sec->getName() << std::string(Name) << b.Sec->getName()
        << a.Sec->getName() << rangeToString(a.Offset, a.Sec->getSize())
        << b.Sec->getName() << rangeToString(b.Offset, b.Sec->getSize());
  }
}

void GNULDBackend::finalizeBeforeWrite() {
  SectionMap::OutputSectionEntryDescList::iterator out, OutBegin, OutEnd;
  LinkerScript &script = LinkModule.getScript();
  OutBegin = script.getSectionMap().getOutputSections().begin();
  OutEnd = script.getSectionMap().getOutputSections().end();

  bool RecalculateOffsets = false;

  ELFSection *prev = nullptr;

  ELFSection *shstrtab = getShStrTab();

  ELFSection *symtab = getSymTab();

  eld::RegisterTimer T("Set Offset of SymTab", "Perform Layout",
                       getConfig().getOptions().printTimingStats());

  for (out = OutBegin; out != OutEnd; ++out) {
    ELFSection *cur = (*out)->getSection();
    if (RecalculateOffsets) {
      uint64_t Offset = prev->getOffset() + prev->getSize();
      alignAddress(Offset, cur->getAddrAlign());
      cur->setOffset(Offset);
    }
    if (cur == symtab || cur == shstrtab) {
      RecalculateOffsets = true;
      if (cur == symtab)
        sizeSymTab();
      if (cur == shstrtab)
        sizeShstrtab();
    }
    prev = cur;
  }
}

bool GNULDBackend::printLayout() {
  eld::RegisterTimer T("Emit Map File", "Diagnostics",
                       getConfig().getOptions().printTimingStats());
  // Emit Map
  TextLayoutPrinter *Printer = LinkModule.getTextMapPrinter();
  if (Printer) {
    Printer->printMapFile(LinkModule);
  }
  // print Cross Reference table, either on stdout
  // or in map file
  if (getConfig().getOptions().getCref())
    printCref(true);

  // Emit YAML Map
  YamlLayoutPrinter *YAMLMapPrinter = LinkModule.getYAMLMapPrinter();
  if (YAMLMapPrinter) {
    YAMLMapPrinter->printLayout(LinkModule, *this);
  }
  return true;
}

std::vector<GNULDBackend::PaddingT>
GNULDBackend::getPaddingBetweenFragments(ELFSection *Section,
                                         const Fragment *StartFrag,
                                         const Fragment *EndFrag) const {

  std::vector<GNULDBackend::PaddingT> Padding;

  if (PaddingMap.find(Section) == PaddingMap.end())
    return Padding;

  int64_t FirstFragEnd =
      StartFrag ? StartFrag->getOffset(getConfig().getDiagEngine()) +
                      StartFrag->getSize()
                : 0;

  int64_t LastFragStart =
      EndFrag ? EndFrag->getOffset(getConfig().getDiagEngine()) : 0;

  for (const PaddingT &padding : PaddingMap.lookup(Section)) {

    if (StartFrag && padding.StartOffset < FirstFragEnd)
      continue;

    if (EndFrag && padding.EndOffset > LastFragStart)
      return Padding;

    if (padding.StartOffset < padding.EndOffset)
      Padding.push_back(padding);
  }
  return Padding;
}

void GNULDBackend::printCref(bool IsPostLTO) const {
  llvm::raw_ostream *Stream;
  TextLayoutPrinter *Printer = LinkModule.getTextMapPrinter();
  if (Printer)
    Stream = &(Printer->getOutputStream());
  else
    Stream = &(llvm::outs());

  eld::RegisterTimer T("Emit CRef", "Diagnostics",
                       getConfig().getOptions().printTimingStats());

  const GeneralOptions::CrefTableType &table =
      getConfig().getOptions().getCrefTable();
  std::vector<const ResolveInfo *> SymVector;
  GeneralOptions::CrefTableType::const_iterator itr = table.begin(),
                                                ite = table.end();
  for (; itr != ite; itr++)
    SymVector.push_back(itr->first);

  std::sort(SymVector.begin(), SymVector.end(),
            [](const ResolveInfo *A, const ResolveInfo *B) {
              return (std::string(A->getNameData()) <
                      std::string(B->getNameData()));
            });

  // GNU linker uses 54 as the column size for the report.
  size_t CRefColumnSize = 54;
  *Stream << "\nCross Reference Table";
  if (!IsPostLTO)
    *Stream << " - Pre LTO phase";
  *Stream << "\n\n";
  *Stream << "Symbol";
  Stream->indent(CRefColumnSize - strlen("Symbol"));
  *Stream << "File\n";

  for (auto i : SymVector) {
    std::string DecoratedName = LinkModule.getNamePool().getDecoratedName(
        i, getConfig().getOptions().shouldDemangle());

    const std::vector<std::pair<const InputFile *, bool>> RefSites =
        table.find(i)->second;

    if (IsPostLTO) {
      LDSymbol *Sym = LinkModule.getNamePool().findSymbol(i->getNameData());
      if (Sym == nullptr || Sym->getResolveInfo()->isBitCode() ||
          !Sym->hasFragRef() ||
          Sym->getFragRef()->getFragment()->getOwningSection()->isIgnore() ||
          Sym->getFragRef()->getFragment()->getOwningSection()->isDiscard())
        continue;
    }
    size_t column = CRefColumnSize;
    if (DecoratedName.size() > (column - 4))
      column = DecoratedName.size() + strlen("Symbol") + 1;

    *Stream << DecoratedName;

    bool First = true;
    for (auto J : RefSites) {
      if (IsPostLTO && J.second)
        continue;

      if (First) {
        Stream->indent(column - DecoratedName.size());
      } else {
        Stream->indent(column);
      }
      First = false;

      *Stream << J.first->getInput()->decoratedPath() << "\n";
    }
  }
  Stream->flush();
}

void GNULDBackend::maybeFillRegion(const OutputSectionEntry *O,
                                   MemoryRegion R) const {
  auto Fill = PaddingMap.find(O->getSection());
  if (Fill == PaddingMap.end())
    return;
  fillRegion(R, Fill->getSecond());
}

void GNULDBackend::fillRegion(MemoryRegion &Region,
                              const std::vector<PaddingT> &FillV) const {
  for (auto &FV : FillV) {
    Expression *Fill = FV.Exp;
    if (!Fill)
      continue;
    uint64_t FillValue = Fill->result();
    uint64_t FillValueSize =
        FillValue > 0xFFFFFFFF
            ? 8
            : (FillValue > 0xFFFF ? 4 : (FillValue > 0xFF ? 2 : 1));
    std::array<uint8_t, sizeof(uint64_t)> Buf;
    llvm::support::endian::write64be(Buf.data(), FillValue);
    uint32_t StartIdx = 8 - FillValueSize;
    for (uint32_t I = 0; I < FV.EndOffset - FV.StartOffset; ++I)
      std::memcpy(Region.begin() + I + FV.StartOffset,
                  Buf.data() + I % FillValueSize + StartIdx, 1);
  }
}

void GNULDBackend::fillValuesFromUser(llvm::FileOutputBuffer &Output) {
  if (!PaddingMap.size())
    return;

  eld::RegisterTimer T("Apply Fill Patterns", "Post Processing",
                       getConfig().getOptions().printTimingStats());

  for (auto &fsections : PaddingMap) {
    ELFSection *Sec = fsections.first;
    MemoryRegion region =
        getFileOutputRegion(Output, Sec->getOffset(), Sec->getSize());
    if (Sec->isNoBits())
      continue;
    fillRegion(region, fsections.second);
  }
}

eld::Expected<void>
GNULDBackend::postProcessing(llvm::FileOutputBuffer &Output) {
  fillValuesFromUser(Output);

  if (EhFrameHeaderFragment) {
    eld::RegisterTimer T("EhFrameHdr Emit", "Post Processing",
                         getConfig().getOptions().printTimingStats());
    MemoryRegion region =
        getFileOutputRegion(Output, 0, Output.getBufferSize());
    eld::Expected<void> ExpEmit =
        EhFrameHeaderFragment->emit(region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpEmit);
  }

  if (SFrameDataFragment) {
    eld::RegisterTimer T("SFrame Emit", "Post Processing",
                         getConfig().getOptions().printTimingStats());
    MemoryRegion region =
        getFileOutputRegion(Output, 0, Output.getBufferSize());
    eld::Expected<void> ExpEmit =
        SFrameDataFragment->emit(region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpEmit);
  }
  return {};
}

void GNULDBackend::applyPluginFragmentReplacements(
    llvm::FileOutputBuffer &Output) {
  eld::RegisterTimer T("Replace Fragments from Plugin", "Post Processing",
                       getConfig().getOptions().printTimingStats("Plugin"));
  for (auto &V : LinkModule.getReplaceFrags()) {
    FragmentRef *F = V.first;
    MemoryArea *M = V.second;
    FragmentRef::Offset Off = F->getOutputOffset(LinkModule, getConfig());
    size_t OutOffset = F->getOutputELFSection()->getOffset() + Off;
    uint8_t *TargetAddr = Output.getBufferStart() + OutOffset;
    llvm::StringRef Contents = M->getContents();
    std::memcpy(TargetAddr, Contents.data(), Contents.size());
  }
}

/// elfSegmentTable - return the reference of the elf segment table
ELFSegmentFactory &GNULDBackend::getELFSegmentTable() const {
  assert(ProgramSegments != nullptr && "Do not create ELFSegmentTable!");
  return *ProgramSegments;
}

/// commonPageSize - the common page size of the target machine.
uint64_t GNULDBackend::getCommonPageSize() const {
  if (getConfig().getOptions().hasCommPageSize())
    return std::min(getConfig().getOptions().getCommPageSize(),
                    getABIPageSize());
  else
    return std::min(TargetDetails->getCommonPageSize(), getABIPageSize());
}

/// abiPageSize - the abi page size of the target machine.
uint64_t GNULDBackend::getABIPageSize() const {
  if (getConfig().getOptions().hasMaxPageSize())
    return getConfig().getOptions().getMaxPageSize();
  else
    return TargetDetails->getABIPageSize(
        LinkModule.getScript().getLinkerScriptHasSectionsCommand());
}

/// isSymbolPreemtible - whether the symbol can be preemted by other
/// link unit
bool GNULDBackend::isSymbolPreemptible(const ResolveInfo &Sym) const {
  if (Sym.isDefine() && Sym.getBinding() == ResolveInfo::Local)
    return false;

  if (Sym.getVisibility() != ResolveInfo::Default && Sym.isUndef())
    return false;

  // Standard symbols like __ehdr_start will be defined by the linker
  // during layout if not already defined by the user. However, relocation
  // scanning happens before layout, so these symbols appear undefined at
  // this point.
  if (Sym.isUndef() && isStandardSymbol(Sym.getNameData())) {
    // The linker will define it locally during layout, so it's not preemptible
    return false;
  }

  // __start_SECTION/__stop_SECTION symbols are defined by the linker as
  // PROTECTED during layout. Relocation scanning happens before layout, so
  // they appear undefined here. Treat them as non-preemptible so the GOT
  // entry gets a RELATIVE relocation rather than GLOB_DAT.
  if (Sym.isUndef() && isSectionMagicSymbol(Sym.getNameData()))
    return false;

  // For ELD, Weak undefined symbols are treated a bit differently from GNU
  // linker.
  //
  // PIC Code
  // ----------
  // With PIC code, global symbols are accessed via the GOT. So we do the
  // below. So when building shared objects/PIE executables we allow weak
  // undefined symbols to be preempted.  Preemption allows a GOT slot to be
  // created allowing preemption. For shared objects, the dynamic linker is
  // going to deposit the right value in the GOT/GOTPLT slot.
  //
  // Non PIC Code
  // -------------
  // The slot is never going to get filled in and will have the value 0.
  // For static/dynamic executables, we never allow weak undefined symbols to
  // be preemptible.
  if (Sym.isWeakUndef()) {
    if (getConfig().getOptions().isPIE())
      return true;
    if (!getConfig().isStaticLink())
      return true;
    if (getConfig().isSharedLibraryOrPIE())
      return true;
    return false;
  }

  if (Sym.isDyn() || Sym.isUndef()) {
    if (getConfig().getOptions().isPIE())
      return true;
    if (getConfig().isStaticLink())
      return false;
    return true;
  }

  if (Sym.getOther() != ResolveInfo::Default)
    return false;

  // PIE also produces an ET_DYN file, but gold checks the "shared" option.
  if (getConfig().getOptions().isPIE())
    return false;

  if (!getConfig().isSharedLibraryOrPIE())
    return false;

  if (getConfig().getOptions().getBsymbolic())
    return false;

  if (getConfig().getOptions().getBsymbolicFunctions() && Sym.isDefine() &&
      Sym.getType() == ResolveInfo::Function)
    return false;

  if (Sym.isHidden())
    return false;

  // An IndirectFunc symbol (i.e., STT_GNU_IFUNC) always needs a plt entry
  if (Sym.getType() == ResolveInfo::IndirectFunc)
    return true;

  const auto VersionInfo = SymbolScopes.find(&Sym);
  if (VersionInfo != SymbolScopes.end() && !(VersionInfo->second->isGlobal()))
    return false;

  return true;
}

/// canIssueUndef- check if we can issue an undefined reference
bool GNULDBackend::canIssueUndef(const ResolveInfo *Sym) {
  // Expect all non-default visibility symbols in shared objects to
  // be defined within
  bool MagicSym = isSectionMagicSymbol(Sym->getNameData()) ||
                  isStandardSymbol(Sym->getNameData());

  // Visibility trumps --unresolved-symbols behavior. Dont check Unresolved
  // symbol policy here. Weak undefined symbols with hidden/protected visibility
  // are valid in shared objects — they resolve to 0 at runtime.
  if (!MagicSym && Sym->isUndef() && !Sym->isWeak() &&
      Sym->getVisibility() != ResolveInfo::Default &&
      getConfig().isSharedLibraryOrPIE())
    return true;

  if (Sym->isBitCode())
    return true;

  // Normal undefined symbol not found anywhere
  if (!MagicSym && Sym->isUndef() && !Sym->isDyn() && !Sym->isWeak() &&
      !Sym->isNull()) {
    bool IgnoreUndef =
        LinkModule.getLinker()->shouldIgnoreUndefine(Sym->isDyn());
    // If we are ignoring undefines, but the symbol visibility is not default
    // the linker still reports it which is insane.
    if (IgnoreUndef && Sym->getVisibility() != ResolveInfo::Default)
      return true;
    if (!IgnoreUndef || getConfig().getOptions().isNoUndefined())
      return true;
  }

  // Reference to a discarded section is not allowed
  if (Sym->getOutputSymbol()->hasFragRef()) {
    ELFSection *S = Sym->getOwningSection();

    // If the section has been marked DISCARD by a plugin, report the undef.
    if (S->isDiscard())
      return true;

    OutputSectionEntry *OutputDesc = S->getOutputSection();
    // Its a real bug if a linker script drives the link and the symbol is in a
    // DISCARD section. Dont check for Unresolved symbol policy here too.
    if ((OutputDesc && OutputDesc->isDiscard() &&
         OutputDesc->getSection()->isAlloc()))
      return true;
  }
  return false;
}
/// symbolNeedsDynRel - return whether the symbol needs a dynamic relocation
bool GNULDBackend::symbolNeedsDynRel(const ResolveInfo &Sym, bool SymHasPLT,
                                     bool IsAbsReloc) const {
  // an undefined reference in the executables should be statically
  // resolved to 0 and no need a dynamic relocation
  if (Sym.isUndef() && !Sym.isDyn() &&
      (getConfig().isNonPIEExecutable() || getConfig().isBinaryOutput()))
    return false;

  // An absolute symbol can be resolved directly if it is local,
  // non-preemptible (e.g. --defsym in a PIE link), or statically linked.
  if (Sym.isAbsolute() &&
      (Sym.getBinding() == ResolveInfo::Local || !isSymbolPreemptible(Sym) ||
       getConfig().isStaticLink()))
    return false;
  if (getConfig().isSharedLibraryOrPIE() && IsAbsReloc)
    return true;
  if (getConfig().isSharedLibraryOrPIE() && !IsAbsReloc &&
      Sym.getVisibility() == ResolveInfo::Hidden)
    return false;
  if (SymHasPLT && ResolveInfo::Function == Sym.getType())
    return false;
  if (!getConfig().isSharedLibraryOrPIE() && SymHasPLT)
    return false;
  if (Sym.isDyn() || Sym.isUndef() || isSymbolPreemptible(Sym))
    return true;

  return false;
}

/// symbolNeedsCopyReloc - return whether the symbol needs a copy relocation
bool GNULDBackend::symbolNeedsCopyReloc(const Relocation &Reloc,
                                        const ResolveInfo &Sym) const {
  // only the reference from dynamic executable to non-function symbol in
  // the dynamic objects may need copy relocation
  if (getConfig().isSharedLibraryOrPIE() || !Sym.isDyn() ||
      Sym.getType() == ResolveInfo::Function || Sym.getSize() == 0)
    return false;

  // TODO: Is this check necessary?
  // if relocation target place is readonly, a copy relocation is needed
  uint32_t Flag = Reloc.getTargetRef()->getOutputELFSection()->getFlags();
  if (0 == (Flag & llvm::ELF::SHF_WRITE))
    return true;

  return false;
}

uint64_t GNULDBackend::getImageBase(bool HasInterp, bool LoadEHdr) const {
  if (auto ImageBase = getConfig().getOptions().getImageBase())
    return *ImageBase;
  return TargetDetails->startAddr(
      LinkModule.getScript().getLinkerScriptHasSectionsCommand(), HasInterp,
      LoadEHdr);
}

llvm::StringRef GNULDBackend::getEntry() const {
  if (getConfig().getOptions().hasEntry())
    return getConfig().getOptions().getEntry();
  return getInfo().entry();
}

const LDSymbol *GNULDBackend::getEntrySymbol() const {
  llvm::StringRef EntryName = getEntry();
  if (!string::isValidCIdentifier(EntryName))
    return nullptr;
  const LDSymbol *EntrySymbol =
      getModule().getNamePool().findSymbol(EntryName.str());
  if (EntrySymbol && EntrySymbol->getResolveInfo() &&
      !EntrySymbol->getResolveInfo()->isDefine())
    return nullptr;
  return EntrySymbol;
}

bool GNULDBackend::isTargetReadOnly(const ELFSection &Input) const {
  if (!Input.isAlloc() || Input.isWritable())
    return false;

  assert(Input.getOutputELFSection());
  if (Input.getOutputELFSection()->isWritable())
    return false;

  assert(Input.getOutputSection());
  for (const RuleContainer *rule : *Input.getOutputSection()) {
    if (rule->getSection()->isWritable())
      return false;
    for (const ELFSection *matched : rule->getMatchedInputSections())
      if (matched->isWritable())
        return false;
  }
  return true;
}

void GNULDBackend::checkAndSetHasTextRel(const ELFSection &Section) {
  if (HasTextRel)
    return;

  // if the target section of the dynamic relocation is ALLOCATE but is not
  // writable, than we should set DF_TEXTREL
  HasTextRel = isTargetReadOnly(Section);
}

bool GNULDBackend::isRelativeReloc(const Relocation *R) const {
  return R->getType() ==
         llvm::object::getELFRelativeRelocationType(getInfo().machine());
}

/// sortRelocation - sort the dynamic relocations to let dynamic linker
/// process relocations more efficiently
void GNULDBackend::sortRelocation(ELFSection &Section) {
  if (!getConfig().getOptions().hasCombReloc())
    return;

  if (Section.getKind() != LinkerSectionKind::DynamicRelocation)
    return;

  if ((Section.getName() != ".rel.dyn") && (Section.getName() != ".rela.dyn"))
    return;

  std::sort(Section.getRelocations().begin(), Section.getRelocations().end(),
            [this](Relocation *X, Relocation *Y) {
              // 1. compare if relocation is relative
              bool XIsRelative = isRelativeReloc(X);
              bool YIsRelative = isRelativeReloc(Y);
              if (XIsRelative != YIsRelative)
                return XIsRelative;

              if (!hasSymInfo(X)) {
                if (hasSymInfo(Y))
                  return true;
              } else if (!hasSymInfo(Y)) {
                return false;
              } else {
                // 2. compare the symbol index
                size_t SymIdxX =
                    getDynSymbolIdx(X->getSymInfo()->getOutputSymbol());
                size_t SymIdxY =
                    getDynSymbolIdx(Y->getSymInfo()->getOutputSymbol());
                if (SymIdxX < SymIdxY)
                  return true;
                if (SymIdxX > SymIdxY)
                  return false;
              }

              // 3. compare the relocation address
              if (X->place(LinkModule, getConfig()) <
                  Y->place(LinkModule, getConfig()))
                return true;
              if (X->place(LinkModule, getConfig()) >
                  Y->place(LinkModule, getConfig()))
                return false;

              // 4. compare the relocation type
              if (X->getType() < Y->getType())
                return true;
              if (X->getType() > Y->getType())
                return false;

              // 5. compare the addend
              if (X->getAddend() < Y->getAddend())
                return true;
              if (X->getAddend() > Y->getAddend())
                return false;

              return false;
            });
}

namespace {

bool shouldIgnoreDiscardedRelocationsFromSection(const ELFSection &Section) {
  return (!Section.isAlloc() && Section.getName().starts_with(".debug")) ||
         Section.isEXIDX() ||
         (Section.isProgBits() && Section.getName() == ".eh_frame");
}

} // namespace

std::optional<uint64_t>
GNULDBackend::lookupTombstoneOverride(const Relocation *R) const {
  const auto &Rules = getConfig().getOptions().getDeadRelocInNonAlloc();
  if (Rules.empty() || getConfig().isLinkPartial())
    return std::nullopt;
  const auto *SourceSection =
      R->getTargetRef()->getFragment()->getOwningSection();
  if (SourceSection->isAlloc())
    return std::nullopt;
  // Callers are expected to call this only for relocations whose target
  // symbol is already being discarded/ignored by the link (in a discarded
  // section, or in a section ignored because its output section is
  // discarded); this is not rechecked here.
  [[maybe_unused]] const auto *Sym = R->getSymInfo()->getOutputSymbol();
  [[maybe_unused]] const auto *TargetSection = R->targetSection();
  [[maybe_unused]] bool SymIsDiscarded =
      Sym->getFragRef() && Sym->getFragRef()->isDiscard();
  [[maybe_unused]] bool TargetSectionIsDiscarded =
      TargetSection &&
      (TargetSection->isIgnore() || TargetSection->isDiscard() ||
       (TargetSection->getOutputSection() &&
        TargetSection->getOutputSection()->isDiscard()));
  assert((SymIsDiscarded || TargetSectionIsDiscarded) &&
         "lookupTombstoneOverride requires an already discarded/ignored "
         "relocation target");
  for (auto It = Rules.rbegin(); It != Rules.rend(); ++It)
    if (It->first.match(SourceSection->getName()))
      return It->second;
  return std::nullopt;
}

bool GNULDBackend::isTargetDiscarded(const Relocation &R) const {
  const LDSymbol *OutSym = R.getSymInfo()->getOutputSymbol();
  if (OutSym->shouldIgnore() ||
      (OutSym->getFragRef() && OutSym->getFragRef()->isDiscard()))
    return true;
  const ELFSection *TargetSection = R.targetSection();
  return TargetSection && TargetSection->isIgnore();
}

uint64_t GNULDBackend::getTombstoneValue(const Relocation *R) const {
  if (auto Value = lookupTombstoneOverride(R))
    return *Value;
  return getDefaultTombstoneValue(R);
}

bool GNULDBackend::maySkipRelocProcessing(Relocation *Reloc) const {
  auto CanSkip = [&](Relocation *Relocation) -> bool {
    const ResolveInfo *Info = Relocation->getSymInfo();
    // bypass the reloc if the section where it sits will be discarded.
    const auto *OwningSection =
        Relocation->getTargetRef()->getFragment()->getOwningSection();
    if (OwningSection->isIgnore())
      return true;

    // bypass the reloc if the section where it sits will be discarded.
    if (OwningSection->isDiscard())
      return true;

    // Symbols ignored should not be looked into.
    const auto *OutSym = Info->getOutputSymbol();
    if (OutSym->shouldIgnore())
      return true;

    if (const FragmentRef *OutFrag = OutSym->getFragRef())
      if (OutFrag->isDiscard() ||
          (OutSym->hasFragRef() &&
           (OutFrag->getFragment()->getOwningSection()->isIgnore() ||
            OutFrag->getFragment()->getOwningSection()->isDiscard()))) {
        if (!shouldIgnoreDiscardedRelocationsFromSection(*OwningSection) &&
            !lookupTombstoneOverride(Relocation)) {
          // ld also reports the name and file of the discarded section. We
          // don't have this information because such sections are not loaded,
          // there are no fragments, and resolve info points to a discard
          // fragment instead.
          getConfig().raise(Diag::error_referenced_discarded_section)
              << Info->getDecoratedName(
                     getConfig().getOptions().shouldDemangle())
              << OwningSection->getName()
              << OwningSection->getInputFile()->getInput()->decoratedPath();
        }
        return true;
      }
    return false;
  };
  return CanSkip(Reloc);
}

bool GNULDBackend::relax() {
  bool Finished = false;
  int iteration = 0;

  // Create file header and program header
  createFileHeader();
  createProgramHeader();

  while (!Finished) {
    auto Start = std::chrono::steady_clock::now();
    if (!convergeLayout())
      return false;

    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    {
      eld::RegisterTimer T("Prepare Relaxation", "Establish Layout",
                           getConfig().getOptions().printTimingStats());
      preRelaxation();
    }

    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    {
      eld::RegisterTimer T("Create Trampolines", "Establish Layout",
                           getConfig().getOptions().printTimingStats());
      mayBeRelax(iteration, Finished);
    }

    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    auto End = std::chrono::steady_clock::now();
    if (LinkModule.getPrinter()->allStats())
      getConfig().raise(Diag::layout_stats)
          << iteration
          << (int)std::chrono::duration<double, std::milli>(End - Start)
                 .count();
    iteration++;
  }

  // Commit any relaxation edits a backend deferred instead of applying
  // eagerly; layout above already accounted for their effect. A backend
  // that rolls an edit back mid-settle asks for another round by leaving
  // finished false, and we recompute program headers before calling it
  // again.
  bool PostRelaxFinished = false;
  while (!PostRelaxFinished) {
    PostRelaxFinished = true;
    postRelax(PostRelaxFinished);
    if (!PostRelaxFinished)
      if (!convergeLayout())
        return false;
  }

  // Print memory regions
  printMemoryRegionsUsage();

  // Warn about RWX segments after the final layout is known.
  if (!getConfig().isLinkPartial())
    warnRWXSegments();

  // Verify memory regions
  verifyMemoryRegions();

  return getConfig().getDiagEngine()->diagnose();
}

MemoryRegion GNULDBackend::getFileOutputRegion(llvm::FileOutputBuffer &Buffer,
                                               size_t Offset, size_t Length) {
  eld::RegisterTimer T("Create File Output Region", "Post Processing",
                       getConfig().getOptions().printTimingStats());
  if (Offset > Buffer.getBufferSize() ||
      (Offset + Length > Buffer.getBufferSize()))
    return MemoryRegion();
  return MemoryRegion(Buffer.getBufferStart() + Offset, Length);
}

void GNULDBackend::evaluateBeforeSectionsAssignments(bool EvaluateAsserts) {
  for (auto &assign : LinkModule.getScript().getAssignments()) {
    // Only evaluate BeforeSections assignments here.
    // AfterSections and AfterOutputSection assignments are evaluated
    // per-OutputSectionEntry in evaluatePostOutputSectionAssignments().
    if (assign->getLevel() != Assignment::BeforeSections)
      continue;
    if (shouldskipAssert(assign)) {
      if (LinkModule.getPrinter()->isVerbose()) {
        std::string ExpressionStr;
        llvm::raw_string_ostream SS(ExpressionStr);
        assign->dumpMap(SS, false, false);
        getConfig().raise(Diag::executing_assert_after_layout_is_complete)
            << SS.str();
      }
      continue;
    }
    if (assign->isProvideOrProvideHidden() && !isProvideSymBeingUsed(assign))
      continue;
    assign->assign(LinkModule, getConfig(), nullptr);
  }
}

void GNULDBackend::evaluateAsserts() {
  for (auto &a : LinkModule.getScript().getAssignments()) {
    if (a->getType() != Assignment::ASSERT)
      continue;
    if (a->hasDot()) {
      if (LinkModule.getPrinter()->isVerbose()) {
        std::string ExpressionStr;
        llvm::raw_string_ostream SS(ExpressionStr);
        a->dumpMap(SS, false, false);
        getConfig().raise(Diag::skipping_executed_asserts) << SS.str();
      }
      continue;
    }
    if (LinkModule.getPrinter()->isVerbose()) {
      std::string ExpressionStr;
      llvm::raw_string_ostream SS(ExpressionStr);
      a->dumpMap(SS, false, false);
      getConfig().raise(Diag::executing_assert_after_layout) << SS.str();
    }
    a->assign(LinkModule, getConfig(), nullptr);
  }
}

void GNULDBackend::mayWarnSection(ELFSection *Sect) const {
  llvm::StringRef SectionName = Sect->getName();
  // If the section has some sort of flag, no need to worry.
  if (Sect->getFlags() != 0)
    return;
  bool RaiseWarn = llvm::StringSwitch<bool>(SectionName)
                       .StartsWith(".text", true)
                       .StartsWith(".rodata", true)
                       .StartsWith(".data", true)
                       .StartsWith(".bss", true)
                       .Default(false);
  if (!RaiseWarn)
    return;
  getConfig().raise(Diag::section_does_not_have_proper_permissions)
      << SectionName << Sect->getInputFile()->getInput()->decoratedPath();
}

/// defineSymbolforCopyReloc
/// For a symbol needing copy relocation, define a copy symbol in the BSS
/// section and all other reference to this symbol should refer to this
/// copy.
/// @note This is executed at `scan relocation' stage.
LDSymbol &GNULDBackend::defineSymbolforCopyReloc(eld::IRBuilder &Builder,
                                                 ResolveInfo *Sym,
                                                 ResolveInfo *OrigSym) {

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  ResolveInfo *CurSym = Sym;
  ResolveInfo *AliasSym = Sym->getAlias();

  eld::RegisterTimer T("Define Symbol for COPY Reloc", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  // If the alias symbol and the aliasee are from different input files,
  // they are not really aliases.
  if (AliasSym &&
      (AliasSym->getResolvedOrigin() != CurSym->getResolvedOrigin())) {
    AliasSym = nullptr;
    Sym->setAlias(nullptr);
  }

  // If the alias has a fragment already, just use the fragment from the alias
  // symbol.
  if (AliasSym && AliasSym->getOutputSymbol() &&
      AliasSym->getOutputSymbol()->hasFragRef()) {
    LDSymbol *CpySym = Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
        Sym->getResolvedOrigin(), Sym->getNameData(),
        (ResolveInfo::Type)Sym->getType(), ResolveInfo::Define,
        ResolveInfo::Global,
        Sym->getSize(), // size
        0x0,            // value
        AliasSym->getOutputSymbol()->getFragRef(),
        (ResolveInfo::Visibility)Sym->getOther());
    CpySym->setShouldIgnore(false);
    return *CpySym;
  }

  // If the alias symbol doesn't have a fragment, first create a fragment for
  // the alias.
  if (AliasSym && AliasSym->getOutputSymbol() &&
      !AliasSym->getOutputSymbol()->hasFragRef())
    Sym = AliasSym;

  // Create a unique section for each copy relocation symbol.
  ELFSection *CopyRelocSect = LinkModule.createInternalSection(
      Module::InternalInputType::CopyRelocSymbols, LinkerSectionKind::Internal,
      ".dynbss." + OrigSym->getName().str(), llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 1);

  uint32_t SecAlign =
      llvm::dyn_cast<eld::ELFFileBase>(OrigSym->getResolvedOrigin())
          ->getELFSection(OrigSym->getOutputSymbol()->getSectionIndex())
          ->getAddrAlign();
  int TrailingZeros =
      std::min(llvm::countr_zero(SecAlign),
               llvm::countr_zero(OrigSym->getOutputSymbol()->getValue()));
  uint32_t addralign = 1U << TrailingZeros;

  // allocate space in BSS for the copy symbol
  Fragment *Frag = make<FillFragment>(getModule(), 0x0, Sym->getSize(),
                                      CopyRelocSect, addralign);
  CopyRelocSect->addFragmentAndUpdateSize(Frag);
  if (LayoutInfo)
    LayoutInfo->recordFragment(CopyRelocSect->getInputFile(), CopyRelocSect,
                               Frag);

  // change symbol binding to Global if it's a weak symbol
  ResolveInfo::Binding Binding = (ResolveInfo::Binding)Sym->getBinding();
  if (Binding == ResolveInfo::Weak)
    Binding = ResolveInfo::Global;

  // Define the copy symbol in the bss section and resolve it
  LDSymbol *CpySym = Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      Sym->getResolvedOrigin(), Sym->getNameData(),
      (ResolveInfo::Type)Sym->getType(), ResolveInfo::Define, Binding,
      Sym->getSize(), // size
      0x0,            // value
      make<FragmentRef>(*Frag, 0x0), (ResolveInfo::Visibility)Sym->getOther());

  CpySym->setShouldIgnore(false);

  if ((CurSym != Sym) && AliasSym && AliasSym->getOutputSymbol() &&
      AliasSym->getOutputSymbol()->hasFragRef()) {
    LDSymbol *new_cur_sym =
        Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
            CurSym->getResolvedOrigin(), CurSym->getNameData(),
            (ResolveInfo::Type)CurSym->getType(), ResolveInfo::Define,
            ResolveInfo::Global,
            CurSym->getSize(), // size
            0x0,               // value
            AliasSym->getOutputSymbol()->getFragRef(),
            (ResolveInfo::Visibility)CurSym->getOther());
    new_cur_sym->setShouldIgnore(false);
    return *new_cur_sym;
  }
  return *CpySym;
}

bool GNULDBackend::checkBssMixing(const ELFSegment &Seg) const {
  const ELFSection *BssSect = nullptr;
  for (const OutputSectionEntry *O : Seg) {
    const ELFSection *cur = O->getSection();
    bool IsCurSectionNoLoad =
        O->getProlog().getType() == OutputSectDesc::NOLOAD;
    bool IsCurBSS = cur->isNoBits() || IsCurSectionNoLoad;
    bool IsTLS = cur->isTLS();
    // Skip .tbss for PT_LOAD and GNU_RELRO as it is not really a section.
    if (IsTLS && IsCurBSS &&
        (Seg.getType() == llvm::ELF::PT_LOAD ||
         Seg.getType() == llvm::ELF::PT_GNU_RELRO))
      continue;
    // If the section is not bss and the size is more than 0
    if (!cur->getSize())
      continue;
    if (BssSect) {
      if (!IsCurSectionNoLoad && !Seg.isNoneSegment() &&
          handleBSS(BssSect, cur)) {
        getConfig().raise(Diag::err_mix_bss_section)
            << cur->getName() << BssSect->getName();
        return false;
      }
    } else if (IsCurBSS) {
      if (IsCurSectionNoLoad)
        break;
      BssSect = cur;
    }
  }
  return true;
}

// Assign offsets.
bool GNULDBackend::assignOffsets(uint64_t Offset) {
  std::vector<OutputSectionEntry *> NonAllocSections;
  std::vector<ELFSegment *> segments = getELFSegmentTable().getSegments();

  ELFSection *prev = nullptr;

  LinkerScript &script = LinkModule.getScript();

  if (!allocateHeaders()) {
    getConfig().raise(Diag::not_enough_space_for_phdrs);
    return false;
  }

  SectionMap::OutputSectionEntryDescList::iterator
      out = script.getSectionMap().getOutputSections().begin(),
      OutEnd = script.getSectionMap().getOutputSections().end();

  SectionMap::OutputSectionEntryDescList OList =
      LinkModule.getScript()
          .getSectionMap()
          .getOutputSectionEntrySectionsForPluginType(
              plugin::Plugin::Type::ControlFileSize);

  // Iterate through all sections to get to the debug sections
  // for assigning offsets to them.
  {
    eld::RegisterTimer T("Get Debug Sections", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    while (out != OutEnd) {
      ELFSection *cur = (*out)->getSection();
      if (!cur->isAlloc() && !cur->isNullKind())
        NonAllocSections.push_back(*out);
      ++out;
    }
  }

  {
    eld::RegisterTimer T("Run File Size Plugin", "Establish Layout",
                         getConfig().getOptions().printTimingStats());

    if (!RunPluginsAndProcessHelper(OList)) {
      LinkModule.setFailure(true);
      return false;
    }
  }

  int64_t BeginOffset = Offset;

  // All segments have not been assigned offsets.
  OffsetsAssigned = false;
  // Add NONE segment.
  if (NoneSegment)
    segments.push_back(NoneSegment);

  // int segment_counter = 0;
  for (auto &Seg : segments) {
    /* llvm::outs() << "Segment ##" << segment_counter << " :";
    for (auto &Sec : *Seg) {
      llvm::outs() << "   " << Sec->name();
    }
    llvm::outs() << "\n";
    segment_counter++;
    */
    std::pair<int64_t, ELFSection *> SF =
        setupSegmentOffset(Seg, prev, BeginOffset);
    BeginOffset = SF.first;
    prev = SF.second;
    // raise an error if there is a BSS section and the following
    // section is non BSS.
    if (!getConfig().getOptions().getAllowBssMixing() && !checkBssMixing(*Seg))
      return false;
  }
  // All segments have offsets assigned.
  OffsetsAssigned = true;

  for (auto &NonAllocSect : NonAllocSections) {
    ELFSection *cur = NonAllocSect->getSection();
    if (prev) {
      if (prev->isNoBits())
        Offset = prev->getOffset();
      else
        Offset = prev->getOffset() + prev->getSize();
    }
    alignAddress((uint64_t &)Offset, cur->getAddrAlign());
    cur->setOffset(Offset);
    if (cur->getSize())
      cur->setWanted(true);
    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    prev = cur;
  }

  // Set the appropriate section information for NOLOAD sections.
  // NOLOAD sections are turned into NOBITS sections as per GNU linker.
  // May be there is some reason behind it. TODO : print a diagnostic note.
  for (auto &Sec : NoLoadSections) {
    auto &Segments = getSegmentsForSection(Sec->getOutputSection());
    // Only set the offset to NOLOAD sections mapped to NOLOAD segments to 0.
    bool IsLoadSegment = true;
    for (auto &S : Segments) {
      if (!S->isLoadSegment())
        IsLoadSegment = false;
    }
    if (!IsLoadSegment)
      Sec->setOffset(0);
  }
  assignOffsetsToSkippedSections();

  return true;
}

bool GNULDBackend::CleanupPlugins(SectionMap::OutputSectionEntryDescList &O) {
  eld::RegisterTimer T("Cleanup", "Plugins",
                       getConfig().getOptions().printTimingStats("Plugin"));
  for (auto &P : O) {
    if (!P->getProlog().getPlugin()->destroy())
      return false;
  }
  return true;
}

bool GNULDBackend::RunPluginsAndProcessHelper(
    SectionMap::OutputSectionEntryDescList &OList, bool MatchSections) {
  {
    eld::RegisterTimer T("VA/File Size Plugin and Process Helper",
                         "Establish Layout",
                         getConfig().getOptions().printTimingStats("Plugin"));

    if (!OList.size())
      return true;

    std::vector<ELFSection *> PluginSections;
    LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
    ObjectBuilder Builder(getConfig(), LinkModule);
    ELFObjectWriter *Writer =
        LinkModule.getLinker()->getObjectLinker()->getWriter();

    // Build the memory blocks.
    for (auto &O : OList) {
      plugin::PluginBase *N = O->getProlog().getPlugin()->getLinkerPlugin();
      plugin::ControlFileSizePlugin *FOP =
          llvm::dyn_cast<plugin::ControlFileSizePlugin>(N);
      plugin::ControlMemorySizePlugin *VAP =
          llvm::dyn_cast<plugin::ControlMemorySizePlugin>(N);

      ELFSection *S = O->getSection();

      if (LayoutInfo)
        LayoutInfo->recordPlugin(S, O->getProlog().getPlugin());

      // Reserve memory region.
      std::error_code ec;
      llvm::sys::MemoryBlock MB = llvm::sys::Memory::allocateMappedMemory(
          S->getSize(), nullptr,
          llvm::sys::Memory::MF_READ | llvm::sys::Memory::MF_WRITE, ec);
      if (ec != std::error_code()) {
        getConfig().raise(Diag::unable_to_reserve_memory) << S->getSize();
        return false;
      }

      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::allocating_memory)
            << S->getSize() << S->getName();

      MemoryRegion mr(reinterpret_cast<uint8_t *>(MB.base()),
                      MB.allocatedSize());
      for (auto &Cur : *O) {
        eld::Expected<void> ExpWrite =
            Writer->writeRegion(Cur->getSection(), mr);
        if (!ExpWrite) {
          getConfig().raiseDiagEntry(std::move(ExpWrite.error()));
          return false;
        }
      }
      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::applying_relocations) << S->getName();
      LinkModule.getLinker()->getObjLinker()->relocation(false);
      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::syncing_relocations) << S->getName();
      LinkModule.getLinker()->getObjLinker()->syncRelocations(
          reinterpret_cast<uint8_t *>(MB.base()));

      // Clear all the fragments.
      if (!MatchSections) {
        for (auto &Cur : *O) {
          Cur->getSection()->clearFragments();
          Cur->getSection()->clearRelocations();
        }
      }

      // Initialize the plugin.
      if (!O->getProlog().getPlugin()->init(LinkModule.getOutputTarWriter())) {
        LinkModule.setFailure(true);
        return false;
      }

      plugin::Block B;
      B.Data = reinterpret_cast<uint8_t *>(MB.base());
      B.Size = S->getSize();
      B.Address = S->getAddr();
      B.Name = std::string(S->getName());

      // Add the Memory Block.
      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::adding_memory_blocks) << S->getName();

      // Add Memory Blocks.
      if (MatchSections)
        VAP->AddBlocks(std::move(B));
      else
        FOP->AddBlocks(std::move(B));

      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::calling_handler) << S->getName();

      // Run the algorithm.
      if (!O->getProlog().getPlugin()->run(
              LinkModule.getScript().getPluginRunList())) {
        LinkModule.setFailure(true);
        return false;
      }

      auto RB = MatchSections ? VAP->GetBlocks() : FOP->GetBlocks();

      if (O->getProlog().getPlugin()->isTraced())
        getConfig().raise(Diag::plugin_returned_blocks)
            << RB.size() << S->getName();

      ELFSection *OutputSection = S;

      uint64_t Offset = 0;
      for (auto &M : RB) {
        ELFSection *N = LinkModule.getScript().getSectionMap().createELFSection(
            M.Name, LinkerSectionKind::Regular, llvm::ELF::SHT_PROGBITS,
            llvm::ELF::SHF_ALLOC, /*EntSize=*/0);
        PluginSections.push_back(N);
        Fragment *Frag = make<RegionFragment>(
            llvm::StringRef(reinterpret_cast<const char *>(M.Data), M.Size),
            OutputSection, Fragment::Type::Region);
        N->addFragmentAndUpdateSize(Frag);
        Frag->setOwningSection(N);
        Frag->setAlignment(M.Alignment);
        Frag->setOffset(Offset);
        Offset = Frag->getOffset(getConfig().getDiagEngine()) + Frag->getSize();
      }
      if (!MatchSections && (Offset > S->getSize()))
        getConfig().raise(Diag::plugin_returned_blocks_more_than_input_size)
            << N->GetName() << Offset << S->getSize();
      OutputSection->setSize(Offset);

      if (!MatchSections) {
        ELFSection *DefaultRuleSection = O->getLastRule()->getSection();
        for (auto &P : PluginSections)
          Builder.moveSection(P, DefaultRuleSection);
      }
    }

    CleanupPlugins(OList);

    if (!MatchSections) {
      return true;
    }

    std::set<OutputSectionEntry *> OutputSectionSet;

    InputFile *input =
        LinkModule.getInternalInput(Module::InternalInputType::Plugin);

    bool HasError = false;

    for (auto &Sec : PluginSections) {
      // Hash of all the required things for Match.
      uint64_t InputFileHash = input->getInput()->getRuleMatchingPathHash();
      uint64_t NameHash = input->getInput()->getArchiveMemberNameHash();
      uint64_t InputSectionHash = Sec->getSectionNameHash();
      SectionMap::mapping pair = LinkModule.getScript().getSectionMap().findIn(
          LinkModule.getScript().getSectionMap().getOutputSections().begin(),
          input->getInput()->getRuleMatchingPath(), *Sec, false,
          input->getInput()->getName(), InputSectionHash, InputFileHash,
          NameHash);
      if (!pair.first) {
        getConfig().raise(Diag::cannot_find_output_section_for_input)
            << Sec->getName();
        HasError = true;
        continue;
      }
      Sec->setOutputSection(pair.first);
      if (IsSectionTracingRequested &&
          getConfig().getOptions().traceSection(Sec))
        getConfig().raise(Diag::section_mapping_info)
            << Sec->getDecoratedName(getConfig().getOptions())
            << pair.first->getSection()->getDecoratedName(
                   getConfig().getOptions());
      Sec->setMatchedLinkerScriptRule(pair.second);
      Builder.moveSection(Sec, pair.second->getSection());
      OutputSectionSet.insert(pair.first);
    }

    // If there have been no sections that matched
    if (HasError)
      return false;

    for (auto &O : OutputSectionSet) {
      O->getSection()->setType(llvm::ELF::SHT_PROGBITS);
      LinkModule.getLinker()->getObjLinker()->createOutputSection(Builder, O,
                                                                  true);
    }
  }

  return true;
}

bool GNULDBackend::RunVAPluginsAndProcess(
    SectionMap::OutputSectionEntryDescList &OList) {
  return (RunPluginsAndProcessHelper(OList, true));
}

void GNULDBackend::pluginLinkSections(OutputSectionEntry *A,
                                      OutputSectionEntry *B) {
  A->getSection()->setLink(B->getSection());
  PluginLinkedSections.insert(A);
  if (LinkModule.getPrinter()->isVerbose())
    getConfig().raise(Diag::chaining_sections) << A->getName() << B->getName();
}

void GNULDBackend::resolveTargetDefinedSymbols() {
  // Resolve target specific standard symbols.
  ResolveInfo *Info = getStandardSymbol("__ehdr_start");
  if (Info)
    Info->setValue(getEhdr()->getAddr(), true);
  ResolveInfo *InfoDSOHandle = getStandardSymbol("__dso_handle");
  if (InfoDSOHandle)
    InfoDSOHandle->setValue(getEhdr()->getAddr(), true);
}

void GNULDBackend::doPostLayout() {
  resolveTargetDefinedSymbols();

  LinkModule.setLinkState(LinkState::CreatingSegments);
  if (!LinkModule.getLinker()
           ->getObjectLinker()
           ->runOutputSectionIteratorPlugin()) {
    LinkModule.setFailure(true);
    return;
  }

  // Update all relative relocations to point to the right fragment.
  {
    eld::RegisterTimer T("Update Relative Relocations", "Do Post Layout",
                         getConfig().getOptions().printTimingStats());
    for (auto &r : RelativeRelocMap) {
      const Relocation *N = r.first;
      Relocation *R = r.second;
      const FragmentRef *NFragRef = N->targetFragRef();
      if (!NFragRef || !NFragRef->getFragment() ||
          !NFragRef->getFragment()->isMergeStr())
        continue;
      R->modifyRelocationFragmentRef(N->targetFragRef());
      R->setAddend(N->getAddend());
    }
  }

  {
    eld::RegisterTimer T("Run VA Plugin", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    SectionMap::OutputSectionEntryDescList OList =
        LinkModule.getScript()
            .getSectionMap()
            .getOutputSectionEntrySectionsForPluginType(
                plugin::Plugin::Type::ControlMemorySize);
    if (!OList.size())
      return;
    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return;
    }
    if (!RunVAPluginsAndProcess(OList)) {
      LinkModule.setFailure(true);
      return;
    }
  }

  {
    eld::RegisterTimer T("Create Script Program Headers", "Establish Layout",
                         getConfig().getOptions().printTimingStats());
    createScriptProgramHdrs();
  }
  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return;
  }
}

LDSymbol *GNULDBackend::canProvideSymbol(ResolveInfo *Rsym) {
  if (Rsym->isBitCode())
    return nullptr;
  return canProvideSymbol(Rsym->getNameData());
}

LDSymbol *GNULDBackend::canProvideSymbol(llvm::StringRef SymName) {
  uint64_t SymVal = 0x0;
  ResolveInfo::Type ResolverType = ResolveInfo::NoType;
  ResolveInfo::Visibility V = ResolveInfo::Default;
  InputFile *File = nullptr;
  auto P = ProvideMap.find(SymName.str());
  auto SymDefIt = SymDefProvideMap.find(SymName);
  const bool HasSymDef = SymDefIt != SymDefProvideMap.end();
  if (P != ProvideMap.end()) {
    if (P->second->isProvideHidden())
      V = ResolveInfo::Hidden;
    ResolverType = ResolveInfo::NoType;
    File = P->second->getInputFileInContext();
    if (!File) {
      getConfig().raise(Diag::internal_error_script_symbol_missing_context)
          << SymName;
      return nullptr;
    }
    P->second->setUsed(true);
  } else if (HasSymDef) {
    ResolverType = std::get<0>(SymDefIt->second);
    SymVal = std::get<1>(SymDefIt->second);
    File = std::get<2>(SymDefIt->second);
  } else
    return nullptr;

  LDSymbol *provided_sym =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              File, SymName.str(), ResolverType, ResolveInfo::Define,
              ResolveInfo::Absolute,
              0x0,                 // size
              SymVal,              // value
              FragmentRef::null(), // FragRef
              V, /* isPostLTOPhase */ false, /* isBitCode */ false);
  if (provided_sym != nullptr) {
    provided_sym->setShouldIgnore(false);
    provided_sym->setScriptDefined();
    if (P != ProvideMap.end())
      P->second->getExpression()->recordSegmentStarts();
    if (HasSymDef && ((getConfig().getOptions().isSymbolTracingRequested() &&
                       getConfig().getOptions().traceSymbol(
                           *(provided_sym->getResolveInfo()))) ||
                      LinkModule.getPrinter()->traceSymDef()))
      getConfig().raise(Diag::note_resolving_from_provide_symdef_file)
          << SymName << File->getInput()->decoratedPath();
  }
  return provided_sym;
}

void GNULDBackend::makeVersionString() {
  if (!CommentSection)
    return;
  std::string VersionString = "Linker: ";
  if (!eld::getVendorName().empty()) {
    VersionString += eld::getVendorName().str();
    VersionString += " ";
  }
  VersionString += "ELD ";
  VersionString += eld::getELDVersion();

  const std::string ELDRepositoryVersion = eld::getELDRepositoryVersion();
  if (!ELDRepositoryVersion.empty()) {
    VersionString += " ";
    VersionString += ELDRepositoryVersion;
  }
  Fragment *F = make<StringFragment>(VersionString, CommentSection);
  CommentSection->addFragmentAndUpdateSize(F);
  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  if (LayoutInfo)
    LayoutInfo->recordFragment(F->getOwningSection()->getInputFile(),
                               F->getOwningSection(), F);
  // Add LLVM revision information as well if available.
  // This check is required because eld do not necessarily have access
  // to LLVM revision information.
  if (!eld::getLLVMRevision().empty() && !eld::getLLVMVersion().empty()) {
    std::string LLVMRevisionInfo = std::string(eld::getVendorName()) + " LLVM ";
    LLVMRevisionInfo += eld::getLLVMVersion();
    LLVMRevisionInfo += " (" + eld::getLLVMRevision().str() + ") ";
    Fragment *LLVMRevisionF =
        make<StringFragment>(LLVMRevisionInfo, CommentSection);
    CommentSection->addFragmentAndUpdateSize(LLVMRevisionF);
    if (LayoutInfo)
      LayoutInfo->recordFragment(
          LLVMRevisionF->getOwningSection()->getInputFile(),
          LLVMRevisionF->getOwningSection(), LLVMRevisionF);
  }
  if (!getConfig().getOptions().getRecordCommandLine())
    return;
  // Add the command line information to the link
  std::string CommandLine = "Command:";
  std::string Separator = "";
  for (auto arg : getConfig().getOptions().getArgs()) {
    if (!arg)
      continue;
    CommandLine.append(Separator);
    Separator = " ";
    CommandLine.append(std::string(arg));
  }
  Fragment *CmdLineFragment = make<StringFragment>(CommandLine, CommentSection);
  CommentSection->addFragmentAndUpdateSize(CmdLineFragment);
  if (LayoutInfo)
    LayoutInfo->recordFragment(
        CmdLineFragment->getOwningSection()->getInputFile(),
        CmdLineFragment->getOwningSection(), CmdLineFragment);
}

bool GNULDBackend::addPhdrsIfNeeded(void) {
  eld::RegisterTimer T("Add Phdrs", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  bool HasFileHdrOrPhdr = false;
  std::optional<PhdrSpec> FirstPTLOAD;

  // Check if the PHDR command lists FILEHDR/PHDR to be
  for (auto &Phdr : LinkModule.getScript().getPhdrList()) {
    if (Phdr->getPhdrSpec().hasFileHdr() || Phdr->getPhdrSpec().hasPhdr())
      HasFileHdrOrPhdr = true;
    if (Phdr->getPhdrSpec().getType() == llvm::ELF::PT_PHDR)
      continue;
    // If the PHDR or FILEHDR is part of the following PT_LOAD and not the first
    // PT_LOAD, its an error.
    if ((Phdr->getPhdrSpec().getType() == llvm::ELF::PT_LOAD) &&
        (Phdr->getPhdrSpec().hasFileHdr() || Phdr->getPhdrSpec().hasPhdr())) {
      if (FirstPTLOAD &&
          (!FirstPTLOAD->hasFileHdr() || !FirstPTLOAD->hasPhdr())) {
        getConfig().raise(Diag::first_pt_load_doesnot_have_phdr);
        return false;
      }
    }
    if (!FirstPTLOAD && Phdr->getPhdrSpec().getType() == llvm::ELF::PT_LOAD)
      FirstPTLOAD = Phdr->getPhdrSpec();
  }

  if (!HasFileHdrOrPhdr)
    return true;

  //
  // Check if file header or program header is requested
  //
  bool HasFileHdr = false;
  bool HasPhdr = false;

  for (auto &Phdr : LinkModule.getScript().getPhdrList()) {
    if (Phdr->getPhdrSpec().hasFileHdr())
      HasFileHdr = true;
    if (Phdr->getPhdrSpec().hasPhdr())
      HasPhdr = true;
  }

  // If FILEHDR is requested, lets add the file hader.
  if (HasFileHdr)
    setNeedEhdr();

  // Add the program header even if only file header is requested. If we dont do
  // this, sections would start right from end of the file header, which is
  // totally wrong.
  if (HasFileHdr || HasPhdr)
    setNeedPhdr();

  // SuccessFul.
  return true;
}

uint64_t GNULDBackend::getSizeOfHeaders() const {
  return (getEhdr() ? getEhdr()->getSize() : 0) +
         (getPhdr() ? getPhdr()->getSize() : 0);
}

uint32_t GNULDBackend::getOneEhdrSize() const {
  if (getConfig().getTargetOptions().is32Bits())
    return sizeof(llvm::ELF::Elf32_Ehdr);
  else
    return sizeof(llvm::ELF::Elf64_Ehdr);
}

uint32_t GNULDBackend::getOnePhdrSize() const {
  if (getConfig().getTargetOptions().is32Bits())
    return sizeof(llvm::ELF::Elf32_Phdr);
  else
    return sizeof(llvm::ELF::Elf64_Phdr);
}

void GNULDBackend::addTargetSpecificSegments() { return; }

bool GNULDBackend::hasFatalError() const {
  if (!getConfig().getDiagEngine()->diagnose()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return true;
  }
  return false;
}

const std::vector<ELFSegment *>
GNULDBackend::getSegmentsForSection(const OutputSectionEntry *O) const {
  std::vector<ELFSegment *> Segments;
  if (!LinkModule.getScript().getPhdrsSpecified())
    return Segments;
  const auto &SectionsIter = SegmentsByOutputSection.find(O);
  if (SectionsIter != SegmentsByOutputSection.end())
    for (auto &S : SectionsIter->second)
      Segments.push_back(S);
  return Segments;
}

size_t GNULDBackend::getGOTSymbolAddr() const {
  ResolveInfo *Info = GOTSymbol->getResolveInfo();
  if (!Info->getOutputSymbol()->hasFragRef())
    return Info->getOutputSymbol()->getValue();
  FragmentRef *FragRef = Info->getOutputSymbol()->getFragRef();
  ELFSection *Section = FragRef->getOutputELFSection();
  return (FragRef->getOutputOffset(LinkModule, getConfig()) +
          Section->getAddr());
}

std::string
GNULDBackend::getCommonSymbolName(const CommonELFSection *CommonSection) const {
  llvm::StringRef SectionName = CommonSection->getName();
  if (SectionName.starts_with("COMMON."))
    return SectionName.substr(llvm::StringRef("COMMON.").size()).str();
  std::vector<std::string> SmallSizes = {"1", "2", "4", "8"};
  for (const std::string &Size : SmallSizes) {
    std::string CommonPrefix = std::string(".scommon.") + Size + ".";
    llvm::StringRef CommonPrefixRef(CommonPrefix);
    if (SectionName.starts_with(CommonPrefixRef))
      return SectionName.substr(CommonPrefixRef.size()).str();
  }
  llvm_unreachable("Invalid CommonELFSection name!");
}

LDSymbol *
GNULDBackend::getCommonSymbol(const CommonELFSection *CommonSection) const {
  std::string CommonSymbolName = getCommonSymbolName(CommonSection);
  LDSymbol *CommonSymbol =
      LinkModule.getNamePool().findSymbol(CommonSymbolName);
  ASSERT(CommonSymbol,
         "Missing common symbol!!. Each CommonELFSection should have a "
         "corresponding common symbol.");
  return CommonSymbol;
}

uint64_t GNULDBackend::getImageStartVMA() const {
  assert(InitialImageVMA.has_value());
  return InitialImageVMA.value();
}

bool GNULDBackend::checkForLinkerScriptPhdrErrors() const {
  LinkerScript &ldscript = LinkModule.getScript();
  SectionMap::OutputSectionEntryDescList::iterator out,
      OutBegin = ldscript.getSectionMap().getOutputSections().begin(),
      OutEnd = ldscript.getSectionMap().getOutputSections().end();
  bool HasError = false;
  for (out = OutBegin; out != OutEnd; ++out) {
    OutputSectionEntry *cur = (*out);
    bool IsCurAllocSection =
        (cur->getSection()->getFlags() & llvm::ELF::SHF_ALLOC);
    if (!IsCurAllocSection)
      continue;
    if (cur->getSection() == getPhdr() || cur->getSection() == getEhdr())
      continue;
    // TBSS sections may not be occupied with a PT_LOAD segment.
    if (cur->getSection()->isTBSS())
      continue;
    // The Note GNU stack is allocatable, if present. We should skip this
    // section from being queried for if the linker script did the right thing.
    if (cur->getSection()->isNoteGNUStack())
      continue;
    if ((*out)->getProlog().getType() == OutputSectDesc::NOLOAD)
      continue;
    if ((*out)->getProlog().hasPlugin())
      continue;
    bool found = false;
    std::vector<ELFSegment *> segments;
    if (SegmentsByOutputSection.find(cur) != SegmentsByOutputSection.end())
      segments = SegmentsByOutputSection.at(cur);
    for (auto &seg : segments) {
      if (seg->getType() == llvm::ELF::PT_LOAD) {
        found = true;
        break;
      }
      if (seg->isNoneSegment() && cur->getSection()->getSize()) {
        getConfig().raise(Diag::warn_loadable_section_in_none_segment)
            << cur->getName();
        found = true;
      }
    }
    if (!found && cur->getSection() && cur->getSection()->getSize()) {
      HasError = true;
      getConfig().raise(Diag::loadable_section_not_in_load_segment)
          << cur->getName();
    }
  }

  HasError = HasError || !getConfig().getDiagEngine()->diagnose();
  return HasError;
}

void GNULDBackend::clearMemoryRegions() {
  for (auto &M : LinkModule.getLinkerScript().getMemoryRegions())
    M->clearMemoryRegion();
}

void GNULDBackend::verifyMemoryRegions() {
  for (auto &M : LinkModule.getLinkerScript().getMemoryRegions())
    M->verifyMemoryUsage(getConfig());
}

bool GNULDBackend::assignMemoryRegions() {
  LinkerScript &script = LinkModule.getScript();
  bool LinkerScriptHasMemoryCommand = LinkModule.getScript().hasMemoryCommand();

  if (!LinkerScriptHasMemoryCommand)
    return true;

  for (auto &out : script.getSectionMap().getOutputSections()) {
    if (out->isDiscard())
      continue;
    for (auto &region : script.getMemoryRegions()) {
      if (region->checkCompatibilityAndAssignMemorySpecToOutputSection(out))
        break;
    }
  }
  bool status = true;
  for (auto &out : script.getSectionMap().getOutputSections()) {
    if (!out->getSection()->isAlloc())
      continue;
    if (out->isDiscard())
      continue;
    if (!out->getEpilog().hasRegion()) {
      status = false;
      getConfig().raise(eld::Diag::error_no_memory_region) << out->getName();
    }
  }
  return status;
}

bool GNULDBackend::isProvideSymBeingUsed(const Assignment *ProvideCmd) const {
  return ProvideCmd->isUsed();
}

eld::Expected<void> GNULDBackend::printMemoryRegionsUsage() {
  if (!getConfig().getOptions().shouldPrintMemoryUsage())
    return eld::Expected<void>();
  if (!LinkModule.getLinkerScript().getMemoryRegions().size())
    return eld::Expected<void>();
  ScriptMemoryRegion::printHeaderForMemoryUsage(llvm::outs());
  for (auto &M : LinkModule.getLinkerScript().getMemoryRegions()) {
    eld::Expected<void> E = M->printMemoryUsage(llvm::outs());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
  }
  return eld::Expected<void>();
}

void GNULDBackend::setDefaultConfigs() {
  if (!getConfig().getOptions().getThreadsEnabled() &&
      !getConfig().isGlobalThreadingEnabled()) {
    getConfig().disableThreadOptions(
        LinkerConfig::EnableThreadsOpt::AllThreads);
    return;
  }

  if (getConfig().getOptions().getThreadsEnabled() &&
      !getConfig().isGlobalThreadingEnabled()) {
    if (getConfig().getOptions().getEmitRelocs())
      getConfig().disableThreadOptions(LinkerConfig::ApplyRelocations);
  }
}

eld::Expected<void>
GNULDBackend::finalizeAndEmitBuildID(llvm::FileOutputBuffer &Buffer) {
  if (!BuildIDNote)
    return eld::Expected<void>();
  auto E = BuildIDNote->finalizeBuildID(Buffer.getBufferStart(),
                                        Buffer.getBufferSize());
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
  auto region = getFileOutputRegion(
      Buffer, BuildIDSection->getOutputELFSection()->getOffset(),
      BuildIDSection->getOutputELFSection()->getSize());
  if (!region.size())
    return eld::Expected<void>();
  BuildIDNote->emit(region, getModule(), getConfig());
  return eld::Expected<void>();
}

void GNULDBackend::resetNewSectionsAddedToLayout() {
  NewSectionsAddedToLayout = false;
}

bool GNULDBackend::isNewSectionsAddedToLayout() const {
  return NewSectionsAddedToLayout;
}

void GNULDBackend::setNewSectionsAddToLayout() {
  NewSectionsAddedToLayout = true;
}

void GNULDBackend::createFileHeader() {
  if (getEhdr())
    return;
  eld::RegisterTimer T("Add File Header", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  LinkerScript &script = LinkModule.getScript();
  ELFHeaderSection = script.getSectionMap().createELFSection(
      "__ehdr__", LinkerSectionKind::Regular, /*Type=*/0, /*Flags=*/0,
      /*EntSize=*/0);
  if (getConfig().getOptions().hasExecuteOnlySegments())
    getEhdr()->setFlags(llvm::ELF::SHF_ALLOC);
  else
    getEhdr()->setFlags(llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR);
  getEhdr()->setSize(getOneEhdrSize());
  getEhdr()->setHasNoFragments();
  getEhdr()->setAddrAlign(getConfig().getTargetOptions().is32Bits() ? 4 : 8);
}

void GNULDBackend::addFileHeaderToLayout() {
  if (!isEhdrNeeded())
    return;
  LinkerScript &script = LinkModule.getScript();
  SectionMap::OutputSectionEntryDescList::iterator out =
      script.getSectionMap().getOutputSections().begin();
  SectionMap::OutputSectionEntryDescList::iterator Iter =
      script.getSectionMap().insert(out + 1, getEhdr());
  getEhdr()->setOffset(0);
  getEhdr()->setSize(getOneEhdrSize());
  getEhdr()->setOutputSection(*Iter);
  setNewSectionsAddToLayout();
  setEhdrInLayout();
}

void GNULDBackend::createProgramHeader() {
  if (getPhdr())
    return;
  eld::RegisterTimer T("Add Program Header", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  LinkerScript &script = LinkModule.getScript();
  ProgramHeaderSection = script.getSectionMap().createELFSection(
      "__pHdr__", LinkerSectionKind::Regular, /*Type=*/0, /*Flags=*/0,
      /*EntSize=*/0);
  getPhdr()->setAddrAlign(getConfig().getTargetOptions().is32Bits() ? 4 : 8);
  if (getConfig().getOptions().hasExecuteOnlySegments())
    getPhdr()->setFlags(llvm::ELF::SHF_ALLOC);
  else
    getPhdr()->setFlags(llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR);
  getPhdr()->setHasNoFragments();
}

void GNULDBackend::addProgramHeaderToLayout() {
  ELFSegment *PhdrSeg =
      getELFSegmentTable().find(llvm::ELF::PT_PHDR, llvm::ELF::PF_R, 0x0);
  if (!isPhdrNeeded()) {
    if (PhdrSeg) {
      OutputSectionEntry *PhdrOutputSection = eld::make<OutputSectionEntry>(
          &LinkModule.getScript().getSectionMap(), getPhdr());
      PhdrSeg->append(PhdrOutputSection);
      PhdrSeg->updateFlag(getSegmentFlag(getPhdr()->getFlags()));
      PhdrSeg->setAlign(getPhdr()->getAddrAlign());
      getPhdr()->setOffset(getOneEhdrSize());
    }
    return;
  }
  LinkerScript &script = LinkModule.getScript();

  SectionMap::OutputSectionEntryDescList::iterator out =
      script.getSectionMap().getOutputSections().begin();
  SectionMap::OutputSectionEntryDescList::iterator Iter;
  if (isEhdrInLayout())
    Iter = script.getSectionMap().insert(out + 2, getPhdr());
  else
    Iter = script.getSectionMap().insert(out + 1, getPhdr());
  getPhdr()->setOutputSection(*Iter);
  getPhdr()->setOffset(getOneEhdrSize());
  if (PhdrSeg) {
    PhdrSeg->append(getPhdr()->getOutputSection());
    PhdrSeg->updateFlag(getSegmentFlag(getPhdr()->getFlags()));
    PhdrSeg->setAlign(getPhdr()->getAddrAlign());
  }
  setNewSectionsAddToLayout();
  setPhdrInLayout();
}

bool GNULDBackend::isOutputSectionInLoadSegment(OutputSectionEntry *OSE) const {
  if (!getLoadSegmentForOutputSection(OSE))
    return false;
  return true;
}

const ELFSegment *
GNULDBackend::getLoadSegmentForOutputSection(OutputSectionEntry *OSE) const {
  auto S = SegmentsByOutputSection.find(OSE);
  if (S == SegmentsByOutputSection.end())
    return nullptr;
  for (auto &Seg : S->second) {
    if (Seg->isLoadSegment())
      return Seg;
  }
  return nullptr;
}

std::optional<std::pair<uint64_t, uint64_t>>
GNULDBackend::getFirstLoadSegmentAddresses() const {
  std::optional<uint64_t> VAddr, PAddr;
  for (auto *Seg : getELFSegmentTable().getSegmentRange()) {
    if (!Seg->isLoadSegment())
      continue;
    for (auto &S : *Seg) {
      if (S->getSection()->getType() == llvm::ELF::PT_NULL)
        continue;
      VAddr = std::min<uint64_t>(VAddr ? VAddr.value()
                                       : std::numeric_limits<uint64_t>::max(),
                                 S->getSection()->getAddr());
      PAddr = std::min<uint64_t>(PAddr ? PAddr.value()
                                       : std::numeric_limits<uint64_t>::max(),
                                 S->getSection()->getPAddr());
    }
    if (VAddr)
      return std::make_pair(VAddr.value(), PAddr.value());
  }
  return std::nullopt;
}

void GNULDBackend::setHeaderAddresses(uint64_t VAddr, uint64_t PAddr) {
  if (isEhdrInLayout()) {
    getEhdr()->setAddr(VAddr);
    getEhdr()->setPaddr(PAddr);
  }
  if (isPhdrInLayout()) {
    getPhdr()->setAddr(VAddr + getOneEhdrSize());
    getPhdr()->setPaddr(PAddr + getOneEhdrSize());
  }
}

bool GNULDBackend::allocateHeaders() {
  if (!isEhdrInLayout() && !isPhdrInLayout())
    return true;

  bool IsEhdrInLoadSegment =
      (getEhdr()->getOutputSection() &&
       isOutputSectionInLoadSegment(getEhdr()->getOutputSection()));
  bool IsPhdrInLoadSegment =
      (getPhdr()->getOutputSection() &&
       isOutputSectionInLoadSegment(getPhdr()->getOutputSection()));

  if (!IsEhdrInLoadSegment && !IsPhdrInLoadSegment) {
    if (LinkModule.getScript().hasSizeOfHeader())
      setHeaderAddresses(getImageStartVMA(), getImageStartVMA());
    return true;
  }

  auto Addresses = getFirstLoadSegmentAddresses();
  if (!Addresses)
    return true;

  auto [VAddr, PAddr] = Addresses.value();
  uint64_t HeaderSize = getSizeOfHeaders();
  if (VAddr < HeaderSize)
    return false;

  uint64_t ModifiedAddr = llvm::alignDown(VAddr - HeaderSize, getABIPageSize());
  uint64_t ModifiedPAddr = PAddr + (ModifiedAddr - VAddr);
  setHeaderAddresses(ModifiedAddr, ModifiedPAddr);
  return true;
}

bool GNULDBackend::verifySegments() const {
  const auto &SegTable = getELFSegmentTable();
  for (const auto &S : SegTable.getSegments()) {
    if (S->empty() && getConfig().showLinkerScriptWarnings())
      getConfig().raise(Diag::warn_empty_segment) << S->getName();
  }
  return true;
}

bool GNULDBackend::setupTLS() {
  ELFSection *FirstTLS = nullptr;
  bool SeenTLS = false;
  bool LastSectTLS = false;
  uint32_t MaxAlignment = 1;
  SectionMap::OutputSectionEntryDescList::iterator out, OutBegin, OutEnd;
  OutBegin = LinkModule.getScript().getSectionMap().getOutputSections().begin();
  OutEnd = LinkModule.getScript().getSectionMap().getOutputSections().end();
  out = OutBegin;
  while (out != OutEnd) {
    auto Sec = (*out)->getSection();
    if (!Sec->getSize()) {
      out++;
      continue;
    }
    if (Sec->isTLS()) {
      if (SeenTLS && !LastSectTLS) {
        getConfig().raise(Diag::non_contiguous_TLS)
            << FirstTLS->getName() << Sec->getName();
      }
      if (!FirstTLS)
        FirstTLS = Sec;
      LastSectTLS = true;
      SeenTLS = true;
    } else {
      LastSectTLS = false;
    }
    if (LastSectTLS && MaxAlignment < Sec->getAddrAlign())
      MaxAlignment = Sec->getAddrAlign();
    out++;
  }
  if (FirstTLS)
    FirstTLS->setAddrAlign(MaxAlignment);
  return SeenTLS;
}

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
void GNULDBackend::initSymbolVersioningSections() {
  const DiagnosticPrinter *DP = getConfig().getPrinter();
  if (DP->traceSymbolVersioning())
    getConfig().raise(Diag::trace_creating_symbol_versioning_section)
        << ".gnu.version";
  GNUVerSymSection = LinkModule.createInternalSection(
      Module::InternalInputType::SymbolVersioning,
      LinkerSectionKind::SymbolVersion, ".gnu.version",
      llvm::ELF::SHT_GNU_versym, llvm::ELF::SHF_ALLOC,
      /*Align=*/2,
      /*EntrySize=*/2);

  // Add .gnu.version_d section creation
  if (DP->traceSymbolVersioning())
    getConfig().raise(Diag::trace_creating_symbol_versioning_section)
        << ".gnu.version_d";
  GNUVerDefSection = LinkModule.createInternalSection(
      Module::InternalInputType::SymbolVersioning,
      LinkerSectionKind::SymbolVersion, ".gnu.version_d",
      llvm::ELF::SHT_GNU_verdef, llvm::ELF::SHF_ALLOC,
      /*Align=*/sizeof(uint32_t));
  GNUVerDefSection->setLink(DynamicStringSection);

  if (DP->traceSymbolVersioning())
    getConfig().raise(Diag::trace_creating_symbol_versioning_section)
        << ".gnu.version_r";
  GNUVerNeedSection = LinkModule.createInternalSection(
      Module::InternalInputType::SymbolVersioning,
      LinkerSectionKind::SymbolVersion, ".gnu.version_r",
      llvm::ELF::SHT_GNU_verneed, llvm::ELF::SHF_ALLOC,
      /*Align=*/sizeof(uint32_t));
  GNUVerNeedSection->setLink(DynamicStringSection);
}
#endif

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
std::string GNULDBackend::getSymbolTableName(const ResolveInfo &R) const {
  if (R.isLocal())
    return std::string(R.getName());

  if (!R.hasVersionInName())
    return std::string(R.getName());

  // Shared-library origin: keep the canonical single-`@` form. The
  // .gnu.version index conveys default-ness for DSO symbols, so dyn-test
  // goldens stay byte-identical.
  InputFile *Origin = R.getResolvedOrigin();
  if (Origin && llvm::isa<ELFDynObjectFile>(Origin))
    return std::string(R.getName());

  // Object origin: reconstruct the GNU-visible form from the canonical
  // single-`@` name plus the default-version flag.
  ParsedVersionedName P = parseVersionedName(R.getName());
  if (P.IsMalformed || P.Version.empty())
    return std::string(R.getName());
  if (R.isDefaultVersion())
    return (P.Base + "@@" + P.Version).str();
  return (P.Base + "@" + P.Version).str();
}

void GNULDBackend::assignOutputVersionIDs() {
  bool ShouldTraceSymbolVersioning =
      LinkModule.getPrinter()->traceSymbolVersioning();
  if (ShouldTraceSymbolVersioning)
    getConfig().raise(Diag::trace_assign_output_version_ids);
  if (DynamicSymbols.empty())
    return;
  // 0 and 1 are reserved!
  uint32_t NextVerID = 2;

  // Map version node names to reserved output version IDs deterministically.
  const auto &VSNodes = LinkModule.getVersionScriptNodes();
  std::unordered_map<std::string, uint16_t> VerNameToID;
  VerNameToID[""] = llvm::ELF::VER_NDX_GLOBAL;
  for (const auto &VSNode : VSNodes) {
    ASSERT(VSNode, "VSNode must not be null!");
    if (VSNode->isAnonymous())
      continue;
    VerNameToID[VSNode->getName().str()] = NextVerID++;
  }
  uint16_t DefaultVersionID = llvm::ELF::VER_NDX_GLOBAL;

  setSymbolVersionID(DynamicSymbols[0], llvm::ELF::VER_NDX_LOCAL);
  if (ShouldTraceSymbolVersioning)
    getConfig().raise(Diag::trace_symbol_to_output_version_id)
        << DynamicSymbols[0]->getNameData() << llvm::ELF::VER_NDX_LOCAL;
  // First, assign default version to any symbol without an explicit one.
  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    if (!getSymbolVersionID(R)) {
      setSymbolVersionID(R, DefaultVersionID);
      if (ShouldTraceSymbolVersioning)
        getConfig().raise(Diag::trace_symbol_to_output_version_id)
            << R->getNameData() << DefaultVersionID;
    }
  }

  // For output-defined symbols with explicit version suffix foo@VER or
  // foo@@VER, assign the version index based on version node names.
  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    if (llvm::isa<ELFDynObjectFile>(R->getResolvedOrigin()) || R->isUndef())
      continue;
    std::string FullName = R->getName().str();
    bool IsDefaultVersionSymbol = false;
    uint16_t VernID = 0;
    VersionSymbol *VernSymbol = getSymbolScope(R);
    auto Pos = FullName.find('@');
    if (!VernSymbol || !R->getVersionName().empty()) {
      llvm::StringRef VerName = R->getVersionName();
      auto It = VerNameToID.find(VerName.str());
      ASSERT(It != VerNameToID.end(), "We should not reach here if the link "
                                      "contains symbols with invalid versions");
      VernID = It->second;
    } else {
      VersionScriptNode *VSN = VernSymbol->getBlock()->getNode();
      llvm::StringRef VerName = (VSN->isAnonymous() ? "" : VSN->getName());
      auto It = VerNameToID.find(VerName.str());
      ASSERT(It != VerNameToID.end(), "Map must contain the entry!");
      VernID = It->second;
    }

    IsDefaultVersionSymbol =
        (Pos == std::string::npos) || R->isDefaultVersion();

    if (!IsDefaultVersionSymbol)
      VernID |= llvm::ELF::VERSYM_HIDDEN;
    setSymbolVersionID(R, VernID);
    if (ShouldTraceSymbolVersioning)
      getConfig().raise(Diag::trace_symbol_to_output_version_id)
          << R->getNameData() << (VernID & ~llvm::ELF::VERSYM_HIDDEN);
  }

  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    ELFDynObjectFile *DynObjFile =
        llvm::dyn_cast<ELFDynObjectFile>(R->getResolvedOrigin());
    if (!DynObjFile)
      continue;
    LDSymbol *Sym = R->getOutputSymbol();
    ASSERT(Sym, "Must not be null!");
    if (R->isUndef())
      continue;
    if (!DynObjFile->hasSymbolVersioningInfo())
      continue;
    uint16_t InputVersionID =
        DynObjFile->getSymbolVersionID(Sym->getSymbolIndex());
    if (InputVersionID == llvm::ELF::VER_NDX_LOCAL ||
        InputVersionID == llvm::ELF::VER_NDX_GLOBAL)
      continue;
    auto VernAuxID = DynObjFile->getOutputVernAuxID(InputVersionID);
    if (VernAuxID == 0) {
      VernAuxID = NextVerID++;
      DynObjFile->setOutputVernAuxID(InputVersionID, VernAuxID);
    }
    setSymbolVersionID(R, VernAuxID);
    if (ShouldTraceSymbolVersioning)
      getConfig().raise(Diag::trace_symbol_to_output_version_id)
          << R->getNameData() << VernAuxID;
  }
}

bool GNULDBackend::validateVersionedSymbolsAndAddImplicitNodes() {
  if (DynamicSymbols.empty())
    return true;

  const auto &VSNodes = LinkModule.getVersionScriptNodes();
  llvm::StringSet<> DefinedVersions;

  for (const auto *VSNode : VSNodes) {
    ASSERT(VSNode, "VSNode must not be null!");
    if (!VSNode->isAnonymous())
      DefinedVersions.insert(VSNode->getName());
  }
  VersionScript *ImplicitVersions = nullptr;
  bool HasError = false;
  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    if (llvm::isa<ELFDynObjectFile>(R->getResolvedOrigin()))
      continue;

    llvm::StringRef VerName = R->getVersionName();
    if (VerName.empty())
      continue;

    InputFile *origin = R->getResolvedOrigin();

    if (R->isUndef()) {
      getConfig().raise(Diag::error_versioned_undef_symbol)
          << origin->getInput()->decoratedPath() << R->getNameData();
      HasError = true;
    } else if (!DefinedVersions.contains(VerName)) {
      if (!getConfig().isBuildingExecutable()) {
        getConfig().raise(Diag::error_missing_version_node)
            << origin->getInput()->decoratedPath() << R->getNonVersionedName()
            << VerName;
        HasError = true;
        continue;
      }

      // Only dynamic exports reach this point. Reuse one node per version name,
      // in deterministic dynamic-symbol order, just as for explicit nodes.
      if (!ImplicitVersions) {
        ImplicitVersions = make<VersionScript>(LinkModule.getInternalInput(
            Module::InternalInputType::SymbolVersioning));
        LinkModule.addVersionScript(ImplicitVersions);
      }
      VersionScriptNode *Node = ImplicitVersions->createVersionScriptNode();
      Node->setName(make<StrToken>(VerName.str()));
      LinkModule.addVersionScriptNode(Node);
      DefinedVersions.insert(VerName);
      setShouldEmitVersioningSections(true);
    }
  }
  return !HasError;
}
#endif

void GNULDBackend::warnRWXSegments() {
  if (!getConfig().getOptions().getWarnRWXSegments())
    return;
  for (auto *Seg : getELFSegmentTable().getSegmentRange()) {
    if (!Seg->isLoadSegment())
      continue;
    uint32_t f = Seg->getFlag();
    if ((f & llvm::ELF::PF_W) && (f & llvm::ELF::PF_X)) {
      getConfig().raise(Diag::warn_rwx_segment)
          << getConfig().getOptions().outputFileName();
      return;
    }
  }
}
