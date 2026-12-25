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
uint64_t alignToELFSpec(uint64_t vma, uint64_t offset, uint64_t segAlign) {
  // Align according to ELF spec.
  if ((vma & (segAlign - 1)) != (offset & (segAlign - 1))) {
    int64_t padding = (vma & (segAlign - 1)) - (offset & (segAlign - 1));
    if (padding < 0)
      padding = segAlign + padding;
    offset += padding;
  }
  return offset;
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

bool GNULDBackend::handleOrphanSection(const ELFSection *elem) const {
  if (!elem->getSize())
    return false;
  if (getConfig().getOptions().getOrphanMode() ==
      GeneralOptions::OrphanMode::Error) {
    getConfig().raise(Diag::err_found_orphan_section)
        << elem->getDecoratedName(getConfig().getOptions());
    return true;
  } else if (getConfig().getOptions().getOrphanMode() ==
             GeneralOptions::OrphanMode::Warn) {
    getConfig().raise(Diag::warn_found_orphan_section)
        << elem->getDecoratedName(getConfig().getOptions());
  }
  return false;
}

bool GNULDBackend::isSymbolStringTableSection(const ELFSection *elem) const {
  if (elem->getType() == llvm::ELF::SHT_SYMTAB ||
      elem->getType() == llvm::ELF::SHT_STRTAB)
    return true;
  return false;
}

bool GNULDBackend::isNonDymSymbolStringTableSection(
    const ELFSection *elem) const {
  if (isSymbolStringTableSection(elem) && !(elem->isAlloc()))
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

  ELFSection *interp = nullptr;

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
        interp = LinkModule.createInternalSection(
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

  if (!interp)
    return eld::Expected<void>();

  Fragment *F = nullptr;
  if (getConfig().getOptions().hasDyld())
    F = make<StringFragment>(getConfig().getOptions().getDyld(), interp);
  else
    F = make<StringFragment>(TargetDetails->getDyld(), interp);
  interp->addFragmentAndUpdateSize(F);

  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();

  if (layoutInfo)
    layoutInfo->recordFragment(F->getOwningSection()->getInputFile(),
                               F->getOwningSection(), F);

  return eld::Expected<void>();
}

ELFSection *GNULDBackend::createOutputSection(llvm::StringRef pName,
                                              LinkerSectionKind pKind,
                                              uint32_t pType, uint32_t pFlag,
                                              uint32_t pAlign) {
  ELFSection *Section =
      LinkModule.createOutputSection(pName.str(), pKind, pType, pFlag, pAlign);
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
    uint32_t ExcludePermissions, int SymBAlign, bool isBSS, bool isBackWards,
    uint32_t SegType) {
  eld::RegisterTimer T("Define Standard Symbols from Segments",
                       "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  LDSymbol *SymA = nullptr;
  LDSymbol *SymB = nullptr;
  ELFSegment *Seg = nullptr;
  if (isBackWards)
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
      if (isBSS)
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

int64_t GNULDBackend::getPLTAddr(ResolveInfo *pInfo) const { return 0; }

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
  ELFSection *section =
      LinkModule.getScript().getSectionMap().find(SectionName.str());
  if (section != nullptr && section->getOutputSection()->getFirstFrag()) {
    FragmentRef *magic_fragref = nullptr;
    Fragment *F = section->getOutputSection()->getFirstFrag();
    if (SymbolName.starts_with("__start_"))
      magic_fragref = make<FragmentRef>(*F, 0x0);
    else
      magic_fragref = make<FragmentRef>(*F, section->getSize());

    ResolveInfo info;
    info.override(*LinkModule.getNamePool().findInfo(SymbolName.str()));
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
      magic_sym->setValue(section->getAddr() + magic_fragref->getOutputOffset(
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
    ELFSection *relaPltSec = getRelaPLT()->getOutputSection()->getSection();
    IRelativeStart->setValue(relaPltSec->getAddr());
    IRelativeEnd->setValue(relaPltSec->getAddr() + relaPltSec->getSize());
    addSectionInfo(IRelativeStart, getRelaPLT());
    addSectionInfo(IRelativeEnd, getRelaPLT());
  }
}

void GNULDBackend::provideSymbols() {
  // PROVIDE symbols which are directly referenced by the user
  std::vector<ResolveInfo *> directlyReferencedProvideSyms;
  // PROVIDE symbols upon which directly referenced PROVIDE symbols
  // depend on.
  std::unordered_set<std::string> indirectlyReferencedProvideSyms;
  for (auto &G : LinkModule.getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    // Check if linker script/target can provide definition
    if (R->isUndef()) {
      LDSymbol *sym = canProvideSymbol(R);
      if (sym && ProvideMap.find(R->getNameData()) != ProvideMap.end())
        directlyReferencedProvideSyms.push_back(R);
    }
  }
  for (const ResolveInfo *R : directlyReferencedProvideSyms)
    findIndirectlyReferencedProvideSyms(R->getNameData(),
                                        indirectlyReferencedProvideSyms);
  for (const std::string &symName : indirectlyReferencedProvideSyms)
    canProvideSymbol(symName);
}

void GNULDBackend::findIndirectlyReferencedProvideSyms(
    llvm::StringRef symName,
    std::unordered_set<std::string> &indirectReferenceProvideSyms) {
  const NamePool &NP = LinkModule.getNamePool();
  auto assign = LinkModule.getAssignmentForSymbol(symName);
  // This happens when an undefined symbol is used in the PROVIDE command.
  // PROVIDE(sym = UNDEF_SYM)
  // UNDEF_SYM does not have any corresponding assignment expression.
  if (!assign)
    return;
  std::unordered_set<std::string> referencedSymNames;
  for (const std::string &name : assign->getSymbolNames()) {
    if (!indirectReferenceProvideSyms.count(name) && !NP.findInfo(name)) {
      indirectReferenceProvideSyms.insert(name);
      findIndirectlyReferencedProvideSyms(name, indirectReferenceProvideSyms);
    }
  }
}

uint64_t GNULDBackend::finalizeTLSSymbol(LDSymbol *pSymbol) {
  // Dont finalize TLS symbols with Partial Link.
  if (getConfig().isLinkPartial()) {
    if (!pSymbol->hasFragRef())
      return pSymbol->getValue();
    return pSymbol->getFragRef()->getOutputOffset(LinkModule, getConfig());
  }

  // ignore if symbol has no fragRef
  // FIXME: This is probably wrong. If a symbol does not have a fragment ref
  // that implies the symbol is undefined, in that case, the symbol index should
  // be 0 instead of 1 (true).
  if (!pSymbol->hasFragRef())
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
  ELFSegment *tls_seg = nullptr;
  for (ELFSegment *seg : tls_segs) {
    if (seg->getMemsz() == 0)
      continue;
    if (!tls_seg || seg->getVaddr() < tls_seg->getVaddr())
      tls_seg = seg;
  }
  if (!tls_seg) {
    getConfig().raise(Diag::error_empty_pt_tls_segment);
    return false;
  }

  uint64_t value =
      pSymbol->getFragRef()->getOutputOffset(LinkModule, getConfig());
  uint64_t addr = pSymbol->getFragRef()->getOutputELFSection()->getAddr();
  return value + addr - tls_seg->getVaddr();
}

/// sizeShstrtab - compute the size of .shstrtab
void GNULDBackend::sizeShstrtab() {
  eld::RegisterTimer T("Compute the size of .shstrtab", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  size_t shstrtab = 0;
  // compute the size of .shstrtab section.
  Module::const_iterator sect, sectEnd = LinkModule.end();
  for (sect = LinkModule.begin(); sect != sectEnd; ++sect) {
    shstrtab += (*sect)->getName().size() + 1;
  } // end of for
  getShStrTab()->setSize(shstrtab);
}

bool GNULDBackend::canSkipSymbolFromExport(ResolveInfo *R, bool isEntry) const {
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
  if (getConfig().getOptions().isPIE() && !isEntry &&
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
    LDSymbol *sym = LinkModule.getNamePool().findSymbol(S->getName());
    assert(sym != nullptr);
    ResolveInfo *rInfo = sym->getResolveInfo();
    if (!rInfo->isUndef() && rInfo->getBinding() != ResolveInfo::Local &&
        rInfo->getVisibility() == ResolveInfo::Default && !sym->shouldIgnore())
      rInfo->setExportToDyn();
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
      ResolveInfo *nonVerSym =
          LinkModule.getNamePool().findInfo(R->getNonVersionedName().str());
      if (nonVerSym) {
        auto nonVerSymScope = SymbolScopes.find(nonVerSym);
        // Only clear export for the non-versioned alias when the
        // version script explicitly marks it local. If there is no
        // scope information, keep the export to satisfy relocations
        // against the unversioned name (e.g., foo).
        if (nonVerSymScope != SymbolScopes.end() &&
            nonVerSymScope->second->isLocal())
          nonVerSym->clearExportToDyn();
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
    bool is32Bits = getConfig().getTargetOptions().is32Bits();
    if (is32Bits)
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
    bool is32Bits = getConfig().getTargetOptions().is32Bits();
    if (is32Bits)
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

  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  // The LSB standard does not allow a .eh_frame section with zero
  // Call Frame Information records. glibc unwind-dw2-fde.c
  // classify_object_over_fdes expects there is a CIE record length 0 as a
  // terminator. Thus we add one unconditionally.
  if (!EhFrameFillerSection->hasFragments()) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::verbose_ehframe_log) << "Creating EhFrame Filler";

    Fragment *ehFrameFillerFragment =
        make<FillFragment>(getModule(), 0, 4, EhFrameFillerSection);
    EhFrameFillerSection->addFragmentAndUpdateSize(ehFrameFillerFragment);
  }

  if (!EhFrameHeaderFragment && EhFrameHeaderSection) {
    if (LinkModule.getPrinter()->isVerbose())
      getConfig().raise(Diag::verbose_ehframe_log) << "Creating EhFrame Hdr";
    EhFrameHeaderFragment =
        make<EhFrameHdrFragment>(EhFrameHeaderSection, EhFrameHdrContainsTable,
                                 getConfig().getTargetOptions().is64Bits());
    if (layoutInfo)
      layoutInfo->recordFragment(EhFrameHeaderSection->getInputFile(),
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
  size_t symIdx = 0;
  for (auto &DynSym : DynamicSymbols) {
    DynSymIndexMap[DynSym->getOutputSymbol()] = symIdx;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    std::string symName = DynSym->getNonVersionedName().str();
#else
    std::string symName = std::string(DynSym->getNameData());
#endif
    DynamicStrings->addString(symName);
    ++symIdx;
  }
  if (getConfig().isSharedLibraryOrPIE()) {
    if (!getConfig().getOptions().getSOName().empty())
      DynamicStrings->addString(getConfig().getOptions().getSOName());
  }

  // add DT_NEEDED
  std::unordered_set<MemoryArea *> addedLibs;
  for (auto &lib : LinkModule.getDynLibraryList()) {
    if (llvm::dyn_cast<ELFFileBase>(lib)->isELFNeeded()) {
      const ELFDynObjectFile *dynObjFile = llvm::cast<ELFDynObjectFile>(lib);
      if (addedLibs.count(dynObjFile->getInput()->getMemArea()))
        continue;
      addedLibs.insert(dynObjFile->getInput()->getMemArea());
      std::size_t SONameOffset =
          DynamicStrings->addString(dynObjFile->getSOName());
      auto DTEntry = getDynamicTable()->reserveNeedEntry();
      DTEntry->tag = llvm::ELF::DT_NEEDED;
      DTEntry->value = SONameOffset;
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
    DTEntry->tag = llvm::ELF::DT_RUNPATH;
    DTEntry->value = RunPathOffset;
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

  bool isStripLocal = (S == GeneralOptions::StripLocals);
  bool isStripTemporaries = (S == GeneralOptions::StripTemporaries);

  size_t strtab = 1;
  std::vector<ResolveInfo *> &RVect = LinkModule.getSymbols();
  uint64_t NumSymbols = 0;
  for (auto &Sym : RVect) {
    if ((isStripLocal && NumSymbols && Sym->isLocal()) ||
        (isStripTemporaries && Sym->isLocal() &&
         llvm::StringRef(Sym->getNameData()).starts_with(".L")) ||
        SymbolsToRemove.count(Sym)) {
      continue;
    }
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    // Suppressed non-canonical versioned aliases are filtered upstream by
    // ObjectLinker::addSymbolToOutput and must not reach here.
    assert(!isNonCanonicalVersionedSym(Sym) &&
           "non-canonical versioned sym leaked past addSymbolToOutput");
    std::string symName = getSymbolTableName(*Sym);
#else
    std::string symName = Sym->getOutputSymbol()->getNameData();
#endif
    strtab += symName.size() + 1;
    ++NumSymbols;
  }
  getStrTab()->setSize(strtab);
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
void GNULDBackend::emitSymbol32(llvm::ELF::Elf32_Sym &pSym, LDSymbol *pSymbol,
                                char *pStrtab, size_t pStrtabsize,
                                size_t pSymtabIdx, bool IsDynSymTab) {
  if (pSymbol->getType() == ResolveInfo::Section)
    pSym.st_name = 0;
  else {
    if (IsDynSymTab) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string name = pSymbol->getNonVersionedName().str();
#else
      std::string name = std::string(pSymbol->getNameData());
#endif
      auto optSymNameOffset = DynamicStrings->getStringOffset(name);
      ASSERT(optSymNameOffset.has_value(),
             "Symbol name must be present in .dynstr!");
      pSym.st_name = optSymNameOffset.value();
    } else {
      pSym.st_name = pStrtabsize;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string SymtabName = getSymbolTableName(*pSymbol->getResolveInfo());
      strcpy((pStrtab + pStrtabsize), SymtabName.c_str());
#else
      strcpy((pStrtab + pStrtabsize), pSymbol->getNameData());
#endif
    }
  }
  if ((pSymbol->getResolveInfo()->isUndef()) || (pSymbol->isDyn()))
    pSym.st_value = 0;
  else
    pSym.st_value = pSymbol->getValue();
  pSym.st_size = getSymbolSize(pSymbol);
  pSym.st_info = getSymbolInfo(pSymbol);
  pSym.st_other = pSymbol->getVisibility();
  pSym.st_shndx = getSymbolShndx(pSymbol).first;
}

/// emitSymbol64 - emit an ELF64 symbol
void GNULDBackend::emitSymbol64(llvm::ELF::Elf64_Sym &pSym, LDSymbol *pSymbol,
                                char *pStrtab, size_t pStrtabsize,
                                size_t pSymtabIdx, bool IsDynSymTab) {
  if (pSymbol->getType() == ResolveInfo::Section)
    pSym.st_name = 0;
  else {
    if (IsDynSymTab) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string name = pSymbol->getNonVersionedName().str();
#else
      std::string name = std::string(pSymbol->getNameData());
#endif
      auto optSymNameOffset = DynamicStrings->getStringOffset(name);
      ASSERT(optSymNameOffset.has_value(),
             "Symbol name (" + name + ") must be present in .dynstr!");
      pSym.st_name = optSymNameOffset.value();
    } else {
      pSym.st_name = pStrtabsize;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      std::string SymtabName = getSymbolTableName(*pSymbol->getResolveInfo());
      strcpy((pStrtab + pStrtabsize), SymtabName.c_str());
#else
      strcpy((pStrtab + pStrtabsize),
             std::string(pSymbol->getNameData()).data());
#endif
    }
  }
  if ((pSymbol->getResolveInfo()->isUndef()) || (pSymbol->isDyn()))
    pSym.st_value = 0;
  else
    pSym.st_value = pSymbol->getValue();
  pSym.st_size = getSymbolSize(pSymbol);
  pSym.st_info = getSymbolInfo(pSymbol);
  pSym.st_other = pSymbol->getVisibility();
  pSym.st_shndx = getSymbolShndx(pSymbol).first;
}

/// emitRegNamePools - emit regular name pools - .symtab, .strtab
///
/// the size of these tables should be computed before layout
/// layout should computes the start offset of these tables
eld::Expected<void>
GNULDBackend::emitRegNamePools(llvm::FileOutputBuffer &pOutput) {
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
      std::unique_ptr<SymDefWriter> symDefWriter(new SymDefWriter(getConfig()));
      eld::Expected<void> E = symDefWriter->init();
      if (!E)
        return E;
      symDefWriter->writeSymDef(LinkModule);
    }
  }

  GeneralOptions::StripSymbolMode S =
      getConfig().getOptions().getStripSymbolMode();

  if (S == GeneralOptions::StripAllSymbols)
    return {};

  bool isStripLocal = (S == GeneralOptions::StripLocals);
  bool isStripTemporaries = (S == GeneralOptions::StripTemporaries);

  // Check if we have symbol tables
  if (!getSymTab())
    return {};

  ELFSection &symtab_sect = *getSymTab();
  ELFSection &strtab_sect = *getStrTab();

  MemoryRegion symtab_region = getFileOutputRegion(
      pOutput, symtab_sect.getOffset(), symtab_sect.getSize());
  MemoryRegion strtab_region = getFileOutputRegion(
      pOutput, strtab_sect.getOffset(), strtab_sect.getSize());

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
  char *strtab = (char *)strtab_region.begin();

  // emit the first ELF symbol
  if (getConfig().getTargetOptions().is32Bits())
    emitSymbol32(symtab32[0], LDSymbol::null(), strtab, 0, 0,
                 /*IsDynSymTab=*/false);
  else
    emitSymbol64(symtab64[0], LDSymbol::null(), strtab, 0, 0,
                 /*IsDynSymTab=*/false);

  SymIndexMap[LDSymbol::null()] = 0;

  size_t symIdx = 1;
  size_t strtabsize = 1;

  std::vector<ResolveInfo *> &symbols = LinkModule.getSymbols();
  std::optional<size_t> firstNonLocal;
  for (auto &S : symbols) {
    SymIndexMap[S->getOutputSymbol()] = symIdx;
    // Null symbol is already emitted.
    if ((isStripLocal && S->isLocal()) ||
        (isStripTemporaries && S->isLocal() &&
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
      emitSymbol32(symtab32[symIdx], S->getOutputSymbol(), strtab, strtabsize,
                   symIdx,
                   /*IsDynSymTab=*/false);
    else
      emitSymbol64(symtab64[symIdx], S->getOutputSymbol(), strtab, strtabsize,
                   symIdx,
                   /*IsDynSymTab=*/false);
    if (getSymbolBinding(S->getOutputSymbol()) != llvm::ELF::STB_LOCAL &&
        !firstNonLocal)
      firstNonLocal = symIdx;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    std::string symName = getSymbolTableName(*S);
#else
    std::string symName = std::string(S->getNameData());
#endif
    strtabsize += symName.length() + 1;
    ++symIdx;
  }
  if (firstNonLocal)
    symtab_sect.setInfo(*firstNonLocal);

  ELFSection &symtab_shndxr_sect = *getSymTabShndxr();
  if (symtab_shndxr_sect.getSize()) {
    MemoryRegion symtab_shndxr_region = getFileOutputRegion(
        pOutput, symtab_shndxr_sect.getOffset(), symtab_shndxr_sect.getSize());
    unsigned *symtab_shndxr =
        reinterpret_cast<unsigned *>(symtab_shndxr_region.begin());
    symtab_shndxr[0] = 0;
    size_t symIdx = 1;
    for (auto &S : symbols) {
      symtab_shndxr[symIdx] = getSymbolShndx(S->getOutputSymbol()).second;
      ++symIdx;
    }
  }
  return {};
}

/// getSectionOrder
unsigned int GNULDBackend::getSectionOrder(const ELFSection &pSectHdr) const {
  bool linkerScriptHasSectionsCommand =
      LinkModule.getScript().getLinkerScriptHasSectionsCommand();
  llvm::StringRef sectionName = pSectHdr.getName();

  // nullptr section should be the "1st" section
  if (LinkerSectionKind::Null == pSectHdr.getKind())
    return SHO_nullptr;

  if (&pSectHdr == getShStrTab())
    return SHO_SHSTRTAB;

  if (&pSectHdr == getSymTab())
    return SHO_SYMTAB;

  if (&pSectHdr == getSymTabShndxr())
    return SHO_SYMTAB_SHNDX;

  if (&pSectHdr == getStrTab())
    return SHO_STRTAB;

  if (pSectHdr.isGroupKind())
    return SHO_GROUP;

  if (pSectHdr.getName() == ".start")
    return SHO_START;

  if (pSectHdr.getName() == ".hash")
    return SHO_NAMEPOOL;

  if (pSectHdr.getName() == ".gnu.hash")
    return SHO_NAMEPOOL;

  if (pSectHdr.getName() == ".dynstr")
    return SHO_NAMEPOOL;

  if (pSectHdr.getName() == ".dynsym")
    return SHO_NAMEPOOL;

  if (pSectHdr.getName() == ".dynamic")
    return SHO_RELRO;

  // if the section is not ALLOC, lay it out until the last possible moment
  if (0 == (pSectHdr.getFlags() & llvm::ELF::SHF_ALLOC)) {
    return SHO_UNDEFINED;
  }

  bool is_write = (pSectHdr.getFlags() & llvm::ELF::SHF_WRITE) != 0;
  bool is_exec = (pSectHdr.getFlags() & llvm::ELF::SHF_EXECINSTR) != 0;
  // TODO: need to take care other possible output sections
  switch (pSectHdr.getKind()) {
  case LinkerSectionKind::Common:
  case LinkerSectionKind::Internal:
  case LinkerSectionKind::OutputSectData:
  case LinkerSectionKind::Regular:
    if (is_exec) {
      if (!linkerScriptHasSectionsCommand && sectionName == ".init")
        return SHO_INIT;
      if (!linkerScriptHasSectionsCommand && sectionName == ".fini")
        return SHO_FINI;
      if (sectionName == ".plt")
        return SHO_PLT;
      return SHO_TEXT;
    } else {
      if (getConfig().getOptions().hasRelro()) {
        if (sectionName == ".data.rel.ro.local")
          return SHO_RELRO_LOCAL;

        // We can use the same function isRELRO for both cases, but we need to
        // also determine the case of Partial RELRO versus Full RELRO. This code
        // is mainly duplicated to assume that.
        // .tbss uses SHO_RELRO for ordering only, so it is placed adjacent to
        // .tdata (also SHO_RELRO) as required for a contiguous PT_TLS.
        // It is NOT a RELRO section for segment-membership purposes; see
        // isRelROSection() which explicitly excludes .tbss.
        if (sectionName == ".ctors" || sectionName == ".data.rel.ro.local" ||
            sectionName == ".data.rel.ro" || sectionName == ".dtors" ||
            sectionName == ".fini_array" || sectionName == ".init_array" ||
            sectionName == ".tdata" || sectionName == ".tbss" ||
            sectionName == ".preinit_array" || sectionName == ".jcr" ||
            sectionName == ".dynamic")
          return SHO_RELRO;

        if (sectionName == ".got" || sectionName == ".got.plt")
          return SHO_RELRO_LAST;
      }

      if (!is_write)
        return SHO_RO;

      if (pSectHdr.isNoBits()) {
        if (pSectHdr.isTLS())
          return SHO_TLS_BSS;
        return SHO_BSS;
      }
      if (pSectHdr.isTLS()) {
        return SHO_TLS_DATA;
      }
      return SHO_DATA;
    }

  case LinkerSectionKind::MergeStr:
    if (pSectHdr.isAlloc())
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
    if (sectionName == ".rel.plt" || sectionName == ".rela.plt")
      return SHO_REL_PLT;
    return SHO_RELOCATION;

  // get the order from target for target specific sections
  case LinkerSectionKind::Target:
    return getTargetSectionOrder(pSectHdr);

  // handle .interp and .note.* sections
  case LinkerSectionKind::Note:
  case LinkerSectionKind::StackNote: {
    if (pSectHdr.getName() == ".interp")
      return SHO_INTERP;
    else if (is_write)
      return SHO_RW_NOTE;
    return SHO_RO_NOTE;
  }

  case LinkerSectionKind::EhFrame:
    // set writable .eh_frame as relro
    if (is_write)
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

bool GNULDBackend::isRelROSection(const ELFSection *section) const {
  llvm::StringRef sectionName = section->getName();
  if (!getConfig().getOptions().hasRelro())
    return false;
  // If GOT and GOTPLT sections are merged to form a single output section, then
  // the section is not part of a RELRO section if -z relro is specified.
  if (isGOTAndGOTPLTMerged() && sectionName == ".got" &&
      !getConfig().getOptions().hasNow())
    return false;
  // .tbss is SHT_NOBITS TLS BSS: it carries no file content and is not
  // covered by PT_GNU_RELRO.  Treating it as a RELRO section suppresses the
  // page-gap that separates the RELRO region from subsequent non-RELRO data
  // and prevents enable_RELRO from being cleared at the right point.
  if (sectionName == ".ctors" || sectionName == ".data.rel.ro.local" ||
      sectionName == ".data.rel.ro" || sectionName == ".dtors" ||
      sectionName == ".fini_array" || sectionName == ".got" ||
      sectionName == ".init_array" || sectionName == ".tdata" ||
      sectionName == ".preinit_array" || sectionName == ".jcr" ||
      sectionName == ".dynamic")
    return true;
  if (getConfig().getOptions().hasNow() && sectionName == ".got.plt")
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
uint64_t GNULDBackend::getSymbolSize(LDSymbol *pSymbol) const {
  // undefined and dynamic symbols should have zero size.
  if (pSymbol->isDyn() || pSymbol->getDesc() == ResolveInfo::Undefined)
    return 0x0;
  return pSymbol->getResolveInfo()->getSize();
}

Relocation::Type GNULDBackend::getCopyRelType() const {
  return TargetDetails->getTargetRelocationType().CopyRelocType;
}

/// getSymbolBinding - compute the ELF st_info binding a symbol is emitted with.
/// sh_info of a symbol table must equal the index of the first symbol whose
/// emitted binding is not STB_LOCAL, so the scan that sets sh_info must use
/// this same classification (e.g. Absolute symbols emit as STB_GLOBAL).
uint8_t GNULDBackend::getSymbolBinding(LDSymbol *pSymbol) const {
  uint8_t bind = 0x0;
  if (pSymbol->getResolveInfo()->isLocal())
    bind = llvm::ELF::STB_LOCAL;
  else if (pSymbol->getResolveInfo()->isGlobal())
    bind = llvm::ELF::STB_GLOBAL;
  else if (pSymbol->getResolveInfo()->isWeak())
    bind = llvm::ELF::STB_WEAK;
  else if (pSymbol->getResolveInfo()->isAbsolute()) {
    // eld's ResolveInfo binding enum stores "absolute-valued" as a distinct
    // binding, so isGlobal()/isWeak() are false here. In ELF this is really a
    // global symbol with SHN_ABS section, so emit STB_GLOBAL.
    bind = llvm::ELF::STB_GLOBAL;
  }

  if (!getConfig().isLinkPartial() &&
      pSymbol->getVisibility() == llvm::ELF::STV_INTERNAL)
    bind = llvm::ELF::STB_LOCAL;

  return bind;
}

/// getSymbolInfo
uint64_t GNULDBackend::getSymbolInfo(LDSymbol *pSymbol) const {
  uint8_t bind = getSymbolBinding(pSymbol);

  uint32_t type = pSymbol->getResolveInfo()->getType();
  // if the IndirectFunc symbol (i.e., STT_GNU_IFUNC) is from dynobj, change
  // its type to Function
  if (type == ResolveInfo::IndirectFunc && pSymbol->isDyn())
    type = ResolveInfo::Function;
  return (type | (bind << 4));
}

/// getSymbolValue - this function is called after layout()
uint64_t GNULDBackend::getSymbolValue(LDSymbol *pSymbol) const {
  if (pSymbol->isDyn())
    return 0x0;

  return pSymbol->getValue();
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
GNULDBackend::getSymbolShndx(LDSymbol *pSymbol) const {
  if (pSymbol->getResolveInfo()->isAbsolute())
    return {llvm::ELF::SHN_ABS, 0};
  if (pSymbol->getResolveInfo()->isCommon() && !pSymbol->hasFragRef())
    return {llvm::ELF::SHN_COMMON, 0};
  if (pSymbol->getResolveInfo()->isUndef() || pSymbol->isDyn())
    return {llvm::ELF::SHN_UNDEF, 0};

  ELFSection *sectionInfo = getSectionInfo(pSymbol);
  if (sectionInfo) {
    if (getSectionIdx(sectionInfo) == -1)
      return {llvm::ELF::SHN_ABS, 0};
    uint64_t index = sectionInfo->getIndex();
    if (index >= llvm::ELF::SHN_LORESERVE)
      return {llvm::ELF::SHN_XINDEX, index};
    return {index, 0};
  }

  if (pSymbol->getResolveInfo()->isDefine() && !pSymbol->hasFragRef())
    return {llvm::ELF::SHN_ABS, 0};

  ELFSection *section =
      pSymbol->getFragRef()->getFragment()->getOwningSection();
  if (section->getOutputSection())
    section = section->getOutputSection()->getSection();

  if (getSectionIdx(section) == -1)
    return {llvm::ELF::SHN_ABS, 0};
  uint64_t index = section->getIndex();
  if (index >= llvm::ELF::SHN_LORESERVE)
    return {llvm::ELF::SHN_XINDEX, index};
  return {index, 0};
}

ELFSection *GNULDBackend::getSectionInfo(LDSymbol *symbol) const {
  auto symToSection = SymbolToSection.find(symbol);
  if (symToSection == SymbolToSection.end())
    return nullptr;
  return symToSection->second;
}

void GNULDBackend::addSectionInfo(LDSymbol *symbol, ELFSection *section) {
  SymbolToSection[symbol] = section;
}

int64_t GNULDBackend::getSectionIdx(ELFSection *S) const {
  auto entry = OutputSectionMap.find(S);
  if (entry == OutputSectionMap.end())
    return -1;
  return entry->second->getIndex();
}

/// getSymbolIdx - called by emitRelocation to get the output symbol table index
size_t GNULDBackend::getSymbolIdx(LDSymbol *pSymbol, bool IgnoreUnknown) const {
  // TODO: IgnoreUnknown was added as a kludge before QTOOL-102747 is resolved.
  // Given that this function dereferenced the past the end iterator, this error
  // probably never legitimately occurs and the error can be replaced with an
  // assertion. However, the callers that pass IgnoreUnknown = true should first
  // figure that the symbol is invalid and do not try to get its index.
  auto Entry = SymIndexMap.find(pSymbol);
  if (Entry == SymIndexMap.end()) {
    if (!IgnoreUnknown)
      getConfig().raise(Diag::symbol_not_found) << pSymbol->getNameData();
    return 0;
  }
  return Entry->second;
}

/// getDynSymbolIdx - get the symbol index of output dynamic symbol table
size_t GNULDBackend::getDynSymbolIdx(LDSymbol *pSymbol) const {
  auto Entry = DynSymIndexMap.find(pSymbol);
  if (Entry == DynSymIndexMap.end()) {
    getConfig().raise(Diag::symbol_not_found) << pSymbol->getNameData();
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
    ELFSection *section = LinkModule.createCommonELFSection(
        std::string("COMMON.") + com_sym->getNameData(), com_sym->getValue(),
        com_sym->getResolvedOrigin());
    Fragment *frag = make<FillFragment>(
        getModule(), 0x0, com_sym->getOutputSymbol()->getSize(), section,
        com_sym->getOutputSymbol()->getValue());
    section->addFragmentAndUpdateSize(frag);
    com_sym->getOutputSymbol()->setFragmentRef(make<FragmentRef>(*frag, 0));
  }
  return true;
}

/// readRelocation - read ELF32_Rel entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf32_Rel &pRel,
                                  Relocation::Type &pType, uint32_t &pSymIdx,
                                  uint32_t &pOffset) const {
  uint32_t r_info = 0x0;
  pOffset = pRel.r_offset;
  r_info = pRel.r_info;
  // FIXME: Why cast to unsigned char? pType is uint32 value!
  pType = static_cast<unsigned char>(r_info);
  pSymIdx = (r_info >> 8);
  return true;
}

/// readRelocation - read ELF32_Rela entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf32_Rela &pRel,
                                  Relocation::Type &pType, uint32_t &pSymIdx,
                                  uint32_t &pOffset, int32_t &pAddend) const {
  uint32_t r_info = 0x0;
  pOffset = pRel.r_offset;
  r_info = pRel.r_info;
  pAddend = pRel.r_addend;

  // FIXME: Why cast to unsigned char? pType is uint32 value!
  pType = static_cast<unsigned char>(r_info);
  pSymIdx = (r_info >> 8);
  return true;
}

/// readRelocation - read ELF64_Rel entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf64_Rel &pRel,
                                  Relocation::Type &pType, uint32_t &pSymIdx,
                                  uint64_t &pOffset) const {
  uint64_t r_info = 0x0;
  pOffset = pRel.r_offset;
  r_info = pRel.r_info;

  pType = static_cast<uint32_t>(r_info);
  pSymIdx = (r_info >> 32);
  return true;
}

/// readRel - read ELF64_Rela entry
bool GNULDBackend::readRelocation(const llvm::ELF::Elf64_Rela &pRel,
                                  Relocation::Type &pType, uint32_t &pSymIdx,
                                  uint64_t &pOffset, int64_t &pAddend) const {
  uint64_t r_info = 0x0;
  pOffset = pRel.r_offset;
  r_info = pRel.r_info;
  pAddend = pRel.r_addend;

  pType = static_cast<uint32_t>(r_info);
  pSymIdx = (r_info >> 32);
  return true;
}

// As these are considerably long functions, lets separate them into multiple
// files so that functionality is easily distinguished.
#include "CreateProgramHeaders.hpp"
#include "CreateScriptProgramHeaders.hpp"

void GNULDBackend::changeSymbolsFromAbsoluteToGlobal(OutputSectionEntry *out) {
  eld::RegisterTimer T("Change Symbol to Global", "Setup Output Section Offset",
                       getConfig().getOptions().printTimingStats());
  for (OutputSectionEntry::iterator in = out->begin(), inEnd = out->end();
       in != inEnd; ++in) {
    for (auto *Assign : (*in)->getSymbolAssignmentsRange()) {
      LDSymbol *symbol = Assign->getSymbol();
      if (symbol && symbol->getResolveInfo()->isAbsolute()) {
        symbol->getResolveInfo()->setBinding(ResolveInfo::Global);
        addSectionInfo(symbol, (*out).getSection());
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
void GNULDBackend::evaluateAssignments(OutputSectionEntry *out) {

  eld::RegisterTimer T("Evaluate Expressions", "Establish Layout",
                       getConfig().getOptions().printTimingStats());

  ELFSection *OutSection = out->getSection();
  ScopedScriptEvalOutputSection Scope(LinkModule.getScript(), OutSection);

  LDSymbol *dotSymbol = LinkModule.getDotSymbol();

  // Initial dot symbol value.
  dotSymbol->setValue(OutSection->getAddr());
  LDSymbol::ValueType InitialDotValue = OutSection->getAddr();

  if (LinkModule.getPrinter()->traceAssignments())
    getConfig().raise(Diag::trace_output_section_addr)
        << (out->getName().empty() ? "<nullptr>" : out->getName())
        << utility::toHex(static_cast<uint64_t>(OutSection->getAddr()))
        << utility::toHex(static_cast<uint64_t>(OutSection->getPAddr()));

  uint64_t offset = 0;

  // Clear all the fill maps.
  if (PaddingMap.find(OutSection) != PaddingMap.end())
    PaddingMap[OutSection].clear();

  PaddingT padding;

  Expression *fillExpression = out->getEpilog().getFillExp();
  if (fillExpression)
    fillExpression->evaluateAndRaiseError();

  padding.Exp = fillExpression;

  bool hasAssignmentsOrFragments = false;

  // Create empty entry
  if (OutputSectionToFrags.find(out) == OutputSectionToFrags.end())
    OutputSectionToFrags[out];

  auto &OutputSectionFragVector = OutputSectionToFrags[out];
  OutputSectionFragVector.clear();

  for (OutputSectionEntry::iterator in = out->begin(), inEnd = out->end();
       in != inEnd; ++in) {

    RuleContainer *CurRule = (*in);
    ELFSection *InSection = CurRule->getSection();
    // Evaluate all assignments at the beginning of input section.
    for (auto *assign : (*in)->getSymbolAssignmentsRange()) {
      if (shouldskipAssert(assign))
        continue;
      // We do not need to evaluate PROVIDE expressions for PROVIDE
      if (assign->isProvideOrProvideHidden() && !isProvideSymBeingUsed(assign))
        continue;
      if (padding.startOffset == -1)
        padding.startOffset = offset;
      uint64_t previousDotValue = dotSymbol->getValue();
      assign->assign(LinkModule, getConfig(), OutSection);
      offset = dotSymbol->getValue() - OutSection->getAddr();
      // Check for backward movement of dot symbol in the current output section
      if ((dotSymbol->getValue() < previousDotValue) &&
          getConfig().showBadDotAssignmentWarnings()) {
        std::string expressionStr;
        llvm::raw_string_ostream SS(expressionStr);
        assign->dumpMap(SS, false, false);
        getConfig().raise(Diag::warn_dot_value_backward_movement)
            << OutSection->getName() << SS.str();
      }
      if (!OutSection->hasNoFragments())
        OutSection->setSize(offset);
      hasAssignmentsOrFragments = true;
      if (assign->getExpression()->getType() == Expression::FILL) {
        if (padding.startOffset != -1 && (offset - padding.startOffset)) {
          padding.endOffset = offset;
          PaddingMap[OutSection].push_back(padding);
        }
        padding.startOffset = offset;
        padding.endOffset = -1;
        padding.Exp = assign->getExpression();
        fillExpression = padding.Exp;
      }
    }
    if (padding.startOffset != -1 && (offset - padding.startOffset)) {
      padding.endOffset = offset;
      PaddingMap[OutSection].push_back(padding);
      padding.Exp = fillExpression;
      padding.startOffset = -1;
      padding.endOffset = -1;
    }
    if (fillExpression) {
      fillExpression->evaluateAndRaiseError();
    }
    typedef llvm::SmallVectorImpl<Fragment *>::iterator FragIter;
    FragIter Begin, End;
    Begin = InSection->getFragmentList().begin();
    End = InSection->getFragmentList().end();
    OutputSectionFragVector.insert(OutputSectionFragVector.end(), Begin, End);
    InSection->setOffset(offset);
    while (Begin != End) {
      Fragment *F = *Begin;
      if (F->isNull()) {
        ++Begin;
        continue;
      }
      auto OwningSection = F->getOwningSection();
      if (OwningSection->isFixedAddr())
        offset = offset + (OwningSection->getAddr() - dotSymbol->getValue());
      hasAssignmentsOrFragments = true;
      F->setOffset(offset);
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
      if (fillExpression)
        getModule().setFragmentPaddingValue(F, fillExpression->result());
      offset = F->getOffset(getConfig().getDiagEngine()) + F->getSize();
      dotSymbol->setValue(OutSection->getAddr() + offset);
      offset = dotSymbol->getValue() - OutSection->getAddr();
      ++Begin;
    }
    CurRule->getSection()->setSize(offset);
    padding.startOffset = offset;
  }
  if (hasAssignmentsOrFragments && !OutSection->hasNoFragments())
    OutSection->setSize(offset);
  if (padding.startOffset != -1) {
    padding.endOffset = OutSection->getSize();
    PaddingMap[OutSection].push_back(padding);
  }

  if (OutSection->isAlloc()) {
    if (OutSection->isTBSS())
      dotSymbol->setValue(OutSection->getAddr());
    else
      dotSymbol->setValue(OutSection->getAddr() + OutSection->getSize());
  }

  // Restore dot-value if OutSection is non-alloc section.
  // dot counter (VMA) should not change in a non-alloc section.
  if (!OutSection->isAlloc())
    dotSymbol->setValue(InitialDotValue);

  if (!(LinkModule.getPrinter()->traceAssignments()))
    return;

  getConfig().raise(Diag::output_section_fill)
      << (out->getName().empty() ? "<nullptr>" : out->getName()) << "\n";
  if (PaddingMap.find(OutSection) != PaddingMap.end()) {
    auto &fvector = PaddingMap[OutSection];
    for (auto &f : fvector) {
      if (f.Exp)
        f.Exp->dump(llvm::errs(), true);
      getConfig().raise(Diag::padding_map)
          << llvm::utostr(f.startOffset) << llvm::utostr(f.endOffset);
    }
  }
}

void GNULDBackend::evaluatePostOutputSectionAssignments(
    OutputSectionEntry *out) {
  eld::RegisterTimer T("Evaluate Expressions", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  if (LinkModule.getPrinter()->traceAssignments())
    getConfig().raise(Diag::output_section_eval)
        << (out->getName().empty() ? "<nullptr>" : out->getName()) << "\n";
  for (auto *assign : out->getPostOutputSectionAssignmentRange()) {
    // We do not need to evaluate PROVIDE expressions for PROVIDE
    // symbols that are not being used in the link.
    if (assign->isProvideOrProvideHidden() && !isProvideSymBeingUsed(assign))
      continue;
    if (shouldskipAssert(assign)) {
      if (LinkModule.getPrinter()->isVerbose()) {
        std::string expressionStr;
        llvm::raw_string_ostream SS(expressionStr);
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
                                       phdrEnd = ldscript.getPhdrList().end();
  ELFSegment *noteGNUStackSegment = nullptr;

  for (; phdr != phdrEnd; ++phdr) {
    uint64_t Flags = 0;
    const PhdrSpec &Spec = (*phdr)->getPhdrSpec();
    if (Expression *FlagExpression = Spec.getFlags()) {
      FlagExpression->evaluateAndRaiseError();
      Flags = FlagExpression->result();
    }
    ELFSegment *segment =
        make<ELFSegment>(Spec.getType(), Flags, Spec.getAtAddress(), &Spec);
    const std::string name = Spec.getName();
    ScriptSegmentsByName[name] = segment;
    segment->setName(name);
    getELFSegmentTable().addSegment(segment);
    // If the linker script requests for a GNU stack segment to be
    // created, the linker should create one by using the properties
    // of the .note.GNU-stack section.
    if (segment->getType() == llvm::ELF::PT_GNU_STACK)
      noteGNUStackSegment = segment;
  }

  addPhdrsIfNeeded();

  SectionMap::OutputSectionEntryDescList::iterator out,
      outBegin = ldscript.getSectionMap().getOutputSections().begin(),
      outEnd = ldscript.getSectionMap().getOutputSections().end();
  OutputSectionEntry *prev = nullptr;
  OutputSectionEntry *cur = nullptr;

  StringList *curPhdrList = nullptr;
  StringList *prevPhdrList = nullptr;
  std::vector<OutputSectionEntry *> sections;

  for (out = outBegin; out != outEnd; ++out) {
    cur = (*out);

    bool isCurNoLoad = (cur->getProlog().getType() == OutputSectDesc::NOLOAD);

    if (cur->getSection()->isFixedAddr())
      continue;

    if (cur->getSection() == getPhdr() || cur->getSection() == getEhdr())
      continue;

    // Attach the Note GNU stack segment to the .note.GNU-stack
    // section.
    if (noteGNUStackSegment && cur->getSection()->isNoteGNUStack()) {
      cur->getSection()->setWantedInOutput(true);
      SegmentsByOutputSection[cur].push_back(noteGNUStackSegment);
      continue;
    }

    bool isCurAllocSection =
        (cur->getSection()->getFlags() & llvm::ELF::SHF_ALLOC);
    curPhdrList = nullptr;

    // All orphan sections that dont have a segment assigned, are assigned to
    // the first segment.
    if (prevPhdrList && !sections.empty()) {
      for (auto &sec : sections)
        SegmentsByOutputSection[sec] = SegmentsByOutputSection[prev];
      sections.clear();
    }

    if (isCurAllocSection) {
      if (cur->getEpilog().hasPhdrs()) {
        curPhdrList = cur->getEpilog().getPhdrs();
        ELFSegment *seg = nullptr;
        for (auto *Token : curPhdrList->getTokenRange()) {
          std::string phdrName = Token->getName();
          auto iter = ScriptSegmentsByName.find(phdrName);
          if (llvm::StringRef(phdrName).lower() == "none") {
            if (!NoneSegment) {
              NoneSegment = make<ELFSegment>(llvm::ELF::PT_NULL);
              NoneSegment->setName("NONE");
            }
            seg = NoneSegment;
          } else if (iter == ScriptSegmentsByName.end()) {
            // This message needs a context because it's also raised.
            // TODO: each phdr name can be associated with a context.
            getConfig().raise(Diag::fatal_segment_not_defined_ldscript)
                << "(layout)" << phdrName;
            return false;
          } else {
            seg = (*iter).getValue();
          }
          SegmentsByOutputSection[cur].push_back(seg);
        }
      } else if (!isCurNoLoad) {
        if (prev->getProlog().getType() == OutputSectDesc::NOLOAD)
          getConfig().raise(Diag::warn_section_no_segment) << cur->getName();
        else if (prevPhdrList) {
          curPhdrList = prevPhdrList;
          // Construct a bucket for the current section before copying it.
          SegmentsByOutputSection[cur];
          // Segments for orphan sections need to be set appropriately.
          SegmentsByOutputSection[cur] = SegmentsByOutputSection[prev];
        } else {
          sections.push_back(cur);
        }
      }
    }
    bool curHasLMA = cur->getProlog().hasLMA();
    // If current section has LMA and previous also has LMA, and both belong to
    // the same segment, error out.
    if (prev && curPhdrList && prevPhdrList && prev->getProlog().hasLMA() &&
        curHasLMA && (prevPhdrList == curPhdrList)) {
      std::string phdrName;
      for (auto *s : curPhdrList->getTokenRange()) {
        phdrName += s->getName();
        phdrName += ",";
      }
      getConfig().raise(Diag::fatal_paddr_ignored)
          << (*out)->getSection()->getName() << phdrName;
      return false;
    }
    prevPhdrList = curPhdrList;
    prev = *(out);
  }
  return false;
}

void GNULDBackend::assignOffsetsToSkippedSections() {
  eld::RegisterTimer T("Assign Offsets to Skipped Sections", "Establish Layout",
                       getConfig().getOptions().printTimingStats());
  ELFSection *prev = nullptr;
  uint64_t offset = 0;
  for (auto &out : LinkModule.getScript().getSectionMap().getOutputSections()) {
    ELFSection *cur = out->getSection();
    if (cur->isNullType()) {
      prev = cur;
      continue;
    }
    if (!cur->hasOffset() && prev) {
      if (prev->isNoBits())
        offset = prev->getOffset();
      else
        offset = prev->getOffset() + prev->getSize();
      cur->setOffset(offset);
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

  ELFSection *prevProgBitsInSegment = nullptr;

  bool isBeginningOfSection = true;

  // Handle PT_TLS segments. These are pretty special that sections part of
  // PT_TLS segment are already part of a PT_LOAD segment (by design), so we
  // cannot assign offsets again.
  bool isTLSSegment = (Seg->getType() == llvm::ELF::PT_TLS);

  int64_t offset = BeginOffset;
  // Sort the sections in the segment. This is to allow decreasing addresses
  // in the same segment and making sure file offset is sane and doesn't
  // become negative.
  Seg->sortSections();

  ELFSegment::iterator iterB = Seg->begin(), iterE = Seg->end(), iterNext;
  auto isSectionNoLoad = [](const ELFSection *S) -> bool {
    OutputSectionEntry *Sec = S->getOutputSection();
    if (!Sec)
      return false;
    return (Sec->getProlog().getType() == OutputSectDesc::NOLOAD);
  };

  if (getConfig().getOptions().getAllowBssConversion()) {
    std::vector<ELFSection *> NoBitsSections;
    for (; iterB != iterE; ++iterB) {
      OutputSectionEntry *outSection = (*iterB);
      ELFSection *cur = outSection->getSection();
      if (cur->hasOffset() || !cur->getSize() || isSectionNoLoad(cur))
        continue;
      iterNext = iterB + 1;
      ELFSection *next = nullptr;
      if (iterNext != iterE)
        next = (*iterNext)->getSection();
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

  iterB = Seg->begin(), iterE = Seg->end();
  for (; iterB != iterE; ++iterB) {
    OutputSectionEntry *outSection = (*iterB);
    ELFSection *cur = outSection->getSection();
    if (cur->hasOffset()) {
      // This can only happen for multiple sections when they
      // get loaded in multiple segments.
      if (offset < (int64_t)(cur->getOffset() + cur->getSize()))
        prev = cur;
      continue;
    }
    if (!cur->isWanted()) {
      cur->setOffset(offset);
      continue;
    }
    if (prev) {
      bool isPrevTBSS = prev->isTBSS();
      // If the linker has not seen a PROGBITS section in the segment
      // treat the new section as though its the start of the segment
      if (isPrevTBSS && !prevProgBitsInSegment)
        isBeginningOfSection = true;
      if (isPrevTBSS && prevProgBitsInSegment &&
          (cur->getType() != llvm::ELF::SHT_NOBITS))
        offset = prevProgBitsInSegment->getOffset() +
                 (cur->getAddr() - prevProgBitsInSegment->getAddr());
      else if (isSectionNoLoad(prev)) {
        if (cur->isNoBits())
          offset = prev->getOffset();
        else if (prevProgBitsInSegment)
          offset = prevProgBitsInSegment->getOffset() +
                   (cur->getAddr() - prevProgBitsInSegment->getAddr());
        else // PROGBITS
          offset =
              prev->getOffset() + (cur->getAddr() - Seg->front()->getAddr());
      } else if (prev->isNoBits()) {
        offset = prev->getOffset();
      } else if ((isBeginningOfSection) ||
                 (cur->getAddr() <= prev->getAddr()) || (cur->isNoBits()))
        offset = prev->getOffset() + prev->getSize();
      else
        offset = prev->getOffset() + (cur->getAddr() - prev->getAddr());
    }
    if (!cur->isNoBits())
      prevProgBitsInSegment = cur;
    if (!cur->isBSS()) {
      if (!outSection->getProlog().hasVMA())
        alignAddress((uint64_t &)offset, cur->getAddrAlign());
    }
    if (isBeginningOfSection && !isTLSSegment) {
      int64_t segMaxAlign = Seg->getMaxSectionAlign();
      int64_t segAlign = Seg->getAlign();
      segAlign = segMaxAlign > segAlign ? segMaxAlign : segAlign;
      int64_t new_offset = alignToELFSpec(cur->getAddr(), offset, segAlign);
      // Check for signed integer overflow, as the address is unsigned.
      if ((cur->getAddr() > (uint64_t)offset) && (new_offset > segAlign) &&
          ((uint64_t)new_offset > cur->getAddr()))
        offset = cur->getAddr();
      else
        offset = new_offset;
      isBeginningOfSection = false;
      BeginOffset = offset;
    }
    cur->setOffset(offset);
    if (IsSectionTracingRequested && getConfig().getOptions().traceSection(cur))
      getConfig().raise(Diag::section_info)
          << cur->getDecoratedName(getConfig().getOptions())
          << utility::toHex(static_cast<uint64_t>(cur->getPAddr()))
          << utility::toHex(static_cast<uint64_t>(cur->getAddr()))
          << utility::toHex(static_cast<uint64_t>(offset)) << Seg->getName()
          << Seg->getType();

    prev = cur;
  }
  return std::make_pair(BeginOffset, isTLSSegment ? P : prev);
}

bool GNULDBackend::setupSegment(ELFSegment *E) {
  uint64_t lower = ULLONG_MAX;
  uint64_t upper = 0;
  uint64_t lower_offset = ULLONG_MAX;
  uint64_t upper_offset = 0;
  uint64_t segAlign = E->getAlign();
  bool canMergePrevious = true;

  eld::RegisterTimer T("Setup Segment", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  for (auto &O : *E) {
    bool isCurSectionNoLoad =
        (O->getProlog().getType() == OutputSectDesc::NOLOAD);
    // If the section is not bss and the size is more than 0
    ELFSection *cur = O->getSection();
    bool isTLS = cur->isTLS();
    bool isCurBSS = cur->isNoBits() || isCurSectionNoLoad;

    // Skip .tbss for PT_LOAD and GNU_RELRO as it is not really a section.
    if ((isTLS && isCurBSS) && (E->getType() == llvm::ELF::PT_LOAD ||
                                E->getType() == llvm::ELF::PT_GNU_RELRO))
      continue;

    // Dont count empty sections.
    if (!cur->getSize())
      continue;

    // For PT_TLS, .tbss is SHT_NOBITS and its sh_offset is inherited from
    // a preceding non-NOBITS section (it occupies no file space).  Exclude
    // .tbss from all file-offset tracking so it doesn't corrupt lower_offset
    // or upper_offset.  Memory-size tracking (lower/upper) is still needed.
    bool isTBSS = isTLS && isCurBSS;
    if (isTBSS && E->getType() == llvm::ELF::PT_TLS) {
      // Only update memory bounds; skip file-offset tracking below.
      if (cur->getAddr() < lower)
        lower = cur->getAddr();
      if ((cur->getAddr() + cur->getSize()) > upper)
        upper = cur->getAddr() + cur->getSize();
      continue;
    }

    // All PT_LOAD segments should be compliant to ELF standard.
    bool isELFCompliant =
        (E->getType() == llvm::ELF::PT_LOAD) &&
        ((cur->getOffset() % segAlign) == (cur->getAddr() % segAlign));

    if (canMergePrevious && (cur->getSize() || cur->isWanted()) &&
        isELFCompliant) {
      E->setOffset(cur->getOffset());
      E->setVaddr(cur->getAddr());
      E->setPaddr(cur->getPAddr());
      canMergePrevious = false;
      lower = cur->getAddr();
      upper = cur->getAddr() + cur->getSize();
      lower_offset = cur->getOffset();
      if (!isCurBSS)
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

    if (!isCurBSS && (cur->getOffset() + cur->getSize()) > upper_offset)
      upper_offset = cur->getOffset() + cur->getSize();
    else if (isCurBSS && cur->getOffset() > upper_offset)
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
    int64_t segmentOffset = 0;
    // update segment info
    for (auto *Seg : getELFSegmentTable().getSegmentRange()) {

      // bypass if there is no section in this segment (e.g., PT_GNU_STACK)
      if (Seg->size() == 0) {
        if (Seg->getType() == llvm::ELF::PT_LOAD)
          Seg->setOffset(segmentOffset);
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

      segmentOffset = FirstSec->getOffset();

      if (!setupSegment(Seg))
        return false;

      segmentOffset += Seg->getFilesz();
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
uint32_t GNULDBackend::getSegmentFlag(const uint32_t pSectionFlag) {
  uint32_t flag = 0x0;
  if ((pSectionFlag & llvm::ELF::SHF_ALLOC) != 0x0)
    flag |= llvm::ELF::PF_R;
  if ((pSectionFlag & llvm::ELF::SHF_WRITE) != 0x0)
    flag |= llvm::ELF::PF_W;
  if ((pSectionFlag & llvm::ELF::SHF_EXECINSTR) != 0x0)
    flag |= llvm::ELF::PF_X;
  if (getConfig().getOptions().hasExecuteOnlySegments() &&
      (flag & llvm::ELF::PF_X))
    flag &= ~llvm::ELF::PF_R;
  return flag;
}

/// setOutputSectionOffset - helper function to set output sections' offset.
bool GNULDBackend::setOutputSectionOffset() {
  LinkerScript &script = LinkModule.getScript();
  uint64_t offset = 0x0;
  ELFSection *prev = nullptr;
  SectionMap::OutputSectionEntryDescList::iterator out, outBegin, outEnd;
  out = outBegin = script.getSectionMap().getOutputSections().begin();
  outEnd = script.getSectionMap().getOutputSections().end();

  uint64_t one_ehdr_size = 0;

  eld::RegisterTimer T("Setup Output Section Offset", "Establish Layout",
                       getConfig().getOptions().printTimingStats());

  if (getConfig().getTargetOptions().is32Bits())
    one_ehdr_size = sizeof(llvm::ELF::Elf32_Ehdr);
  else
    one_ehdr_size = sizeof(llvm::ELF::Elf64_Ehdr);

  // Set initial dot symbol value.
  LDSymbol *dotSymbol = LinkModule.getNamePool().findSymbol(".");

  evaluateBeforeSectionsAssignments();
  while (out != outEnd) {
    ELFSection *cur = (*out)->getSection();

    bool isCurAlloc = cur->isAlloc();

    // Initialize value of dot symbol. For partial linking there is no real VMA.
    dotSymbol->setValue(0);

    // Ignore Null sections and non allocatable sections
    if ((cur->isNullKind()) && (prev == nullptr)) {
      offset = one_ehdr_size;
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
        offset = prev->getOffset();
      else
        offset = prev->getOffset() + prev->getSize();
    }
    if (!cur->isNoBits())
      alignAddress(offset, cur->getAddrAlign());
    cur->setOffset(offset);
    if (isCurAlloc && cur->getSize())
      changeSymbolsFromAbsoluteToGlobal(*out);
    prev = cur;
    evaluatePostOutputSectionAssignments(*out);
    ++out;
  }
  return true;
}

void GNULDBackend::checkCrossReferencesHelper(InputFile *input) {
  ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(input);
  if (!ObjFile)
    return;
  for (auto &rs : ObjFile->getRelocationSections()) {
    if (rs->isIgnore())
      continue;
    if (rs->isDiscard())
      continue;

    for (auto &relocation : rs->getLink()->getRelocations()) {
      // bypass the reloc if the symbol is in the discarded input section
      ResolveInfo *info = relocation->getSymInfo();

      if (!info->getOutputSymbol()->hasFragRef() &&
          ResolveInfo::Section == info->getType() &&
          ResolveInfo::Undefined == info->getDesc())
        continue;

      ELFSection *target_sect =
          relocation->getTargetRef()->getFragment()->getOwningSection();
      // bypass the reloc if the section where it sits will be discarded.
      if (target_sect->isIgnore())
        continue;

      if (target_sect->isDiscard())
        continue;

      // Symbols ignored should not be looked into.
      if (info->getOutputSymbol()->shouldIgnore())
        continue;

      // scan relocation
      getRelocator()->checkCrossReferences(*relocation, *input, *target_sect);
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
  bool sawPhdr = false;
  for (const StrToken *Tok : Sec->getEpilog().getPhdrs()->getTokenRange()) {
    uint32_t type = llvm::ELF::PT_NULL;
    for (const auto *Phdr : Script.getPhdrList())
      if (Phdr->getPhdrSpec().getName() == Tok->getName()) {
        type = Phdr->getPhdrSpec().getType();
        break;
      }
    if (type == llvm::ELF::PT_LOAD)
      return false;
    sawPhdr = true;
  }
  return sawPhdr;
}

/// placeOutputSections - place output sections based on SectionMap
bool GNULDBackend::placeOutputSections() {
  typedef std::vector<ELFSection *> Orphans;
  bool isPartialLink = getConfig().isLinkPartial();
  Orphans orphans;
  bool isError = false;
  LinkerScript &script = LinkModule.getScript();
  SectionMap &sectionMap = script.getSectionMap();
  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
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
          isError |= handleOrphanSection(elem);
        orphans.push_back(elem);
      }

      OutputSectionEntry *unwantedSection = elem->getOutputSection();
      if (unwantedSection && !unwantedSection->hasOrder())
        unwantedSection->setOrder(getSectionOrder(*elem));

      if (wanted) {
        SectionMap::OutputSectionEntryDescList::iterator out, outBegin, outEnd,
            outMatched;
        outBegin = sectionMap.begin();
        outEnd = sectionMap.end();
        outMatched = sectionMap.end();
        if (!getConfig().getOptions().shouldEmitUniqueOutputSections()) {
          for (out = outBegin; out != outEnd; ++out) {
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
                if (!elem->isInGroup() || !isPartialLink) {
                  (*out)->setOrder(getSectionOrder(*elem));
                  if (outMatched == sectionMap.end())
                    outMatched = out;
                }
              }
            }
          } // for each output section description
        }

        out = outMatched;
        if (out != outEnd) {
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
              isError |= handleOrphanSection(elem);
            orphans.push_back(elem);
          }
        }
      }
    } // for each section in Module
  }

  // set up sections in SectionMap but do not exist at all.
  uint32_t flag = 0x0;
  bool linkerScriptHasSectionsCommand =
      LinkModule.getScript().getLinkerScriptHasSectionsCommand();
  unsigned int order = 0;
  bool debugSectionSeen = false;
  OutputSectDesc::Type type = OutputSectDesc::LOAD;
  {
    eld::RegisterTimer T("Set Section Permissions", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (auto &elem : sectionMap) {
      ELFSection *cur = (elem)->getSection();
      if (cur->isNullKind() || cur->isNoteGNUStack() || cur->isNoteKind()) {
        (elem)->setOrder(getSectionOrder(*cur));
        (elem)->getProlog().setType(type);
        flag = cur->getFlags();
      } else if (cur->isDebugKind()) {
        order = getSectionOrder(*cur);
        elem->setOrder(order);
        flag = cur->getFlags();
        debugSectionSeen = true;
      } else if (!cur->getFlags() &&
                 (cur->isWanted() || linkerScriptHasSectionsCommand)) {
        elem->setOrder(order);
        if (!getConfig().isLinkPartial()) {
          if (debugSectionSeen && !cur->getSize())
            cur->setFlags(flag);
          llvm::StringRef name = cur->getName();
          if (name.starts_with(".debug") || name.starts_with(".zdebug") ||
              name.starts_with(".line") || name.starts_with(".stab")) {
            if (!cur->isIgnore() && !cur->isDiscard())
              cur->setKind(LinkerSectionKind::Debug);
            cur->setType(llvm::ELF::SHT_PROGBITS);
            cur->setFlags(cur->getFlags());
            debugSectionSeen = true;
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
          flag = cur->getFlags();
        }
      } else {
        flag = cur->getFlags();
        if (!linkerScriptHasSectionsCommand) {
          order = getSectionOrder(*cur);
          (elem)->setOrder(order);
        } else {
          order = (elem)->getOrder();
        }
        type = (elem)->getProlog().getType();
      }
    } // for each output section description
  }

  // sort output section orders if there is no default ldscript
  if (!linkerScriptHasSectionsCommand) {
    eld::RegisterTimer T("Sort Output Section Order", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    std::stable_sort(
        sectionMap.begin(), sectionMap.end(),
        [](const OutputSectionEntry *LHS, const OutputSectionEntry *RHS) {
          return LHS->getOrder() < RHS->getOrder();
        });
  }

  // place orphan sections
  {
    eld::RegisterTimer T("Place Orphan Sections", "Place Output Sections",
                         getConfig().getOptions().printTimingStats());
    for (auto &orphan : orphans) {
      if (layoutInfo)
        layoutInfo->recordOrphanSection();
      size_t order = getSectionOrder(*orphan);
      SectionMap::OutputSectionEntryDescList::iterator out, outBegin, outEnd;
      outBegin = sectionMap.begin();
      outEnd = sectionMap.end();

      if ((orphan)->getKind() == LinkerSectionKind::Null)
        out = sectionMap.insert(outBegin, orphan);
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
        int numSections = -1;
        SectionMap::OutputSectionEntryDescList::iterator lastFit = outEnd,
                                                         lastLoadFit = outEnd;
        for (out = outBegin; out != outEnd; ++out) {
          if (numSections && (*out)->isDiscard() && (order <= SHO_UNDEFINED))
            break;
          if ((*out)->getOrder() > order) {
            if (!linkerScriptHasSectionsCommand)
              break;
          } else if (linkerScriptHasSectionsCommand) {
            lastFit = out;
            if (orphan->isAlloc() &&
                !isInNonLoadSegment(*out, LinkModule.getScript()))
              lastLoadFit = out;
          }
          ++numSections;
        }
        if (lastLoadFit != outEnd)
          lastFit = lastLoadFit;
        // lastFit points at the entry to follow; insert after it. No fit
        // (outEnd) means the orphan outranks everything, so insert at front.
        if (linkerScriptHasSectionsCommand)
          out = (lastFit == outEnd) ? outBegin : ++lastFit;
        if (orphan->getOutputSection())
          out = sectionMap.insert(out, orphan->getOutputSection());
        else {
          out = sectionMap.insert(out, orphan);
          if (orphan->hasSectionData()) {
            for (auto &f : orphan->getFragmentList())
              f->getOwningSection()->setOutputSection(*out);
          }
        }
      }
      orphan->setOutputSection(*out);
      (*out)->setOrder(order);
      if (linkerScriptHasSectionsCommand &&
          (orphan->getFlags() & llvm::ELF::SHF_ALLOC) == llvm::ELF::SHF_ALLOC) {
        SectionMap::OutputSectionEntryDescList::iterator prev = --out;
        SectionMap::OutputSectionEntryDescList::iterator cur = ++out;
        // Move section assignments only if the orphan section and the previous
        // section prior to the orphan section have the same permissions.
        // Behavior seen from GNU.
        if ((out != sectionMap.begin() && ((*cur)->getSection()->getFlags() ==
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
             out = sectionMap.begin(),
             outEnd = sectionMap.end();
         out != outEnd; ++out) {
      ELFSection *cur = (*out)->getSection();
      uint32_t type = (*out)->getProlog().getType();
      if (type == OutputSectDesc::DEFAULT_TYPE)
        (*out)->getProlog().setType(OutputSectDesc::LOAD);
      else if (type == OutputSectDesc::PROGBITS) {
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
      uint32_t flag = (*out)->getProlog().getFlag();
      if (flag != OutputSectDesc::DEFAULT_PERMISSIONS) {
        uint32_t old_flag = cur->getFlags();
        uint32_t new_flag = flag | old_flag;
        // If its an empty section, use user specified flag
        // as the default flag.
        if (!cur->getSize())
          new_flag = flag;
        getConfig().raise(Diag::change_section_perm)
            << ELFSection::getELFPermissionsStr(new_flag)
            << ELFSection::getELFPermissionsStr(old_flag) << cur->getName();
        cur->setFlags(new_flag);
      }
    }
  }

  return !isError;
}

/// layout - layout method
bool GNULDBackend::layout() {
  bool isPartialLink = getConfig().isLinkPartial();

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
  if (isPartialLink) {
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
  if (!isPartialLink) {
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
  if (!isPartialLink) {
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
    if (!Diverged.outputSection && !Diverged.assignment)
      break;
    PrevSnap = std::move(CurSnap);
  }
  if (Diverged.outputSection) {
    if (const ELFSection *S = Diverged.outputSection->getSection())
      getConfig().raise(Diag::note_section_address_not_converging)
          << S->getName() << MaxIterations;
  } else if (Diverged.assignment) {
    const Assignment &A = *Diverged.assignment;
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
    A.vma = Sec->getAddr();
    A.lma = Sec->getPAddr();
    S.outSections.insert({O, A});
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
    S.assignmentValues.push_back(A->getValue());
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
    if (Idx >= Prev.assignmentValues.size() ||
        Idx >= Cur.assignmentValues.size() ||
        Prev.assignmentValues[Idx] != Cur.assignmentValues[Idx])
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
    auto PrevIt = Prev.outSections.find(O);
    auto CurIt = Cur.outSections.find(O);
    if (PrevIt == Prev.outSections.end() || CurIt == Cur.outSections.end()) {
      Result.outputSection = O;
      break;
    }
    const SectionAddrs &A = PrevIt->second;
    const SectionAddrs &B = CurIt->second;
    if (A.vma != B.vma || A.lma != B.lma) {
      Result.outputSection = O;
      break;
    }
  }
  Result.assignment = findAssignmentDivergence(Prev, Cur);
  return Result;
}

// Create or return an already created relocation output section for partial
// linking.
ELFSection *GNULDBackend::getOutputRelocationSection(ELFSection *S,
                                                     ELFSection *rs) {
  // Find if there is a relocation section for the Output Section
  auto R = RelocationSectionForOutputSection.find(S);
  if (R == RelocationSectionForOutputSection.end()) {
    std::string outputName = getOutputRelocSectName(
        std::string(S->getName()), getRelocator()->getRelocSectionType());
    ELFSection *output_sect =
        LinkModule.createOutputSection(outputName, rs->getKind(), rs->getType(),
                                       rs->getFlags(), rs->getAddrAlign());
    output_sect->setEntSize(rs->getEntSize());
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
    Module::obj_iterator input, inEnd = LinkModule.objEnd();
    for (input = LinkModule.objBegin(); input != inEnd; ++input) {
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
        ELFSection *section = rs->getLink();
        if (section->getOutputSection())
          section = section->getOutputSection()->getSection();

        ELFSection *output_sect = getOutputRelocationSection(section, rs);

        // set output relocation section link
        const ELFSection *input_link = rs->getLink();
        assert(nullptr != input_link && "Illegal input relocation section.");

        // get the linked output section
        ELFSection *output_link = nullptr;

        OutputSectionEntry *outputSection = input_link->getOutputSection();
        if (outputSection)
          output_link = outputSection->getSection();
        else
          output_link = LinkModule.getSection(input_link->getName().str());

        rs->setOutputSection(output_sect->getOutputSection());

        assert(nullptr != output_link);

        output_sect->setLink(output_link);

        for (auto &reloc : rs->getLink()->getRelocations())
          output_sect->addRelocation(reloc);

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
  size_t sectionIdx = 0;
  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  std::vector<ELFSection *> outputSections;
  for (auto &out : LinkModule.getScript().getSectionMap().getOutputSections()) {
    ELFSection *cur = out->getSection();
    if (cur->isWanted() || cur->getSize() ||
        cur->getKind() == LinkerSectionKind::Null) {
      if (cur->isNullType() && !cur->getName().empty())
        continue;
      if (layoutInfo)
        layoutInfo->recordOutputSection();
      OutputSectionMap[cur] = cur;
      LinkModule.addOutputSection(cur);
      cur->setIndex(sectionIdx++);
      if (cur->getSize())
        outputSections.push_back(cur);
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
  std::vector<SectionOffset> fileOffs;
  for (ELFSection *sec : outputSections) {
    if (!sec->isNoBits())
      fileOffs.push_back({sec, sec->getOffset()});
  }
  checkOverlap("file", fileOffs, false);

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
  for (ELFSection *sec : outputSections) {
    if (sec->getSize() > 0 && (sec->isAlloc() && !sec->isTLS())) {
      // Warn if section address is not a multiple of aligment
      // Same behaviour as LLD
      if (sec->getAddr() % sec->getAddrAlign() != 0 &&
          getConfig().showLinkerScriptWarnings())
        getConfig().raise(Diag::warn_address_not_aligned)
            << utility::toHex(static_cast<uint64_t>(sec->getAddr()))
            << sec->getName() << sec->getAddrAlign();
      vmas.push_back({sec, sec->getAddr()});
    }
  }
  checkOverlap("virtual address", vmas, true);

  // Finally, check that the load addresses don't overlap. This will usually be
  // the same as the virtual addresses but can be different when using a linker
  // script with AT(). Skip SHT_NOBITS sections as they have no physical content
  // in the output file.
  std::vector<SectionOffset> lmas;
  for (ELFSection *sec : outputSections) {
    if (sec->getSize() > 0 && (sec->isAlloc() && !sec->isTLS()) &&
        !sec->isNoBits()) {
      lmas.push_back({sec, sec->getPAddr()});
    }
  }
  checkOverlap("load address", lmas, false);
  return true;
}

std::string GNULDBackend::rangeToString(uint64_t addr, uint64_t len) {
  return "[0x" + llvm::utohexstr(addr) + ", 0x" +
         llvm::utohexstr(addr + len - 1) + "]";
}
// Check whether sections overlap for a specific address range (file offsets,
// load and virtual addresses).
void GNULDBackend::checkOverlap(llvm::StringRef name,
                                std::vector<SectionOffset> &sections,
                                bool isVirtualAddr) {
  llvm::sort(sections, [=](const SectionOffset &a, const SectionOffset &b) {
    return a.offset < b.offset;
  });

  // Finding overlap is easy given a vector is sorted by start position.
  // If an element starts before the end of the previous element, they overlap.
  for (size_t i = 1, end = sections.size(); i < end; ++i) {
    SectionOffset a = sections[i - 1];
    SectionOffset b = sections[i];
    if (b.offset >= a.offset + a.sec->getSize())
      continue;

    // OVERLAY members intentionally share a VMA; permit that overlap only for
    // sections belonging to the same overlay.
    OutputSectionEntry *A = a.sec->getOutputSection();
    OutputSectionEntry *B = b.sec->getOutputSection();
    if (isVirtualAddr && A && B && A->hasOverlayDesc() &&
        A->getOverlayDesc() == B->getOverlayDesc())
      continue;

    getConfig().raise(Diag::error_section_overlap)
        << a.sec->getName() << std::string(name) << b.sec->getName()
        << a.sec->getName() << rangeToString(a.offset, a.sec->getSize())
        << b.sec->getName() << rangeToString(b.offset, b.sec->getSize());
  }
}

void GNULDBackend::finalizeBeforeWrite() {
  SectionMap::OutputSectionEntryDescList::iterator out, outBegin, outEnd;
  LinkerScript &script = LinkModule.getScript();
  outBegin = script.getSectionMap().getOutputSections().begin();
  outEnd = script.getSectionMap().getOutputSections().end();

  bool recalculateOffsets = false;

  ELFSection *prev = nullptr;

  ELFSection *shstrtab = getShStrTab();

  ELFSection *symtab = getSymTab();

  eld::RegisterTimer T("Set Offset of SymTab", "Perform Layout",
                       getConfig().getOptions().printTimingStats());

  for (out = outBegin; out != outEnd; ++out) {
    ELFSection *cur = (*out)->getSection();
    if (recalculateOffsets) {
      uint64_t offset = prev->getOffset() + prev->getSize();
      alignAddress(offset, cur->getAddrAlign());
      cur->setOffset(offset);
    }
    if (cur == symtab || cur == shstrtab) {
      recalculateOffsets = true;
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
  TextLayoutPrinter *printer = LinkModule.getTextMapPrinter();
  if (printer) {
    printer->printMapFile(LinkModule);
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
GNULDBackend::getPaddingBetweenFragments(ELFSection *section,
                                         const Fragment *StartFrag,
                                         const Fragment *EndFrag) const {

  std::vector<GNULDBackend::PaddingT> Padding;

  if (PaddingMap.find(section) == PaddingMap.end())
    return Padding;

  int64_t FirstFragEnd =
      StartFrag ? StartFrag->getOffset(getConfig().getDiagEngine()) +
                      StartFrag->getSize()
                : 0;

  int64_t LastFragStart =
      EndFrag ? EndFrag->getOffset(getConfig().getDiagEngine()) : 0;

  for (const PaddingT &padding : PaddingMap.lookup(section)) {

    if (StartFrag && padding.startOffset < FirstFragEnd)
      continue;

    if (EndFrag && padding.endOffset > LastFragStart)
      return Padding;

    if (padding.startOffset < padding.endOffset)
      Padding.push_back(padding);
  }
  return Padding;
}

void GNULDBackend::printCref(bool pIsPostLTO) const {
  llvm::raw_ostream *stream;
  TextLayoutPrinter *printer = LinkModule.getTextMapPrinter();
  if (printer)
    stream = &(printer->outputStream());
  else
    stream = &(llvm::outs());

  eld::RegisterTimer T("Emit CRef", "Diagnostics",
                       getConfig().getOptions().printTimingStats());

  const GeneralOptions::CrefTableType &table =
      getConfig().getOptions().getCrefTable();
  std::vector<const ResolveInfo *> symVector;
  GeneralOptions::CrefTableType::const_iterator itr = table.begin(),
                                                ite = table.end();
  for (; itr != ite; itr++)
    symVector.push_back(itr->first);

  std::sort(symVector.begin(), symVector.end(),
            [](const ResolveInfo *A, const ResolveInfo *B) {
              return (std::string(A->getNameData()) <
                      std::string(B->getNameData()));
            });

  // GNU linker uses 54 as the column size for the report.
  size_t CRefColumnSize = 54;
  *stream << "\nCross Reference Table";
  if (!pIsPostLTO)
    *stream << " - Pre LTO phase";
  *stream << "\n\n";
  *stream << "Symbol";
  stream->indent(CRefColumnSize - strlen("Symbol"));
  *stream << "File\n";

  for (auto i : symVector) {
    std::string DecoratedName = LinkModule.getNamePool().getDecoratedName(
        i, getConfig().getOptions().shouldDemangle());

    const std::vector<std::pair<const InputFile *, bool>> refSites =
        table.find(i)->second;

    if (pIsPostLTO) {
      LDSymbol *sym = LinkModule.getNamePool().findSymbol(i->getNameData());
      if (sym == nullptr || sym->getResolveInfo()->isBitCode() ||
          !sym->hasFragRef() ||
          sym->getFragRef()->getFragment()->getOwningSection()->isIgnore() ||
          sym->getFragRef()->getFragment()->getOwningSection()->isDiscard())
        continue;
    }
    size_t column = CRefColumnSize;
    if (DecoratedName.size() > (column - 4))
      column = DecoratedName.size() + strlen("Symbol") + 1;

    *stream << DecoratedName;

    bool first = true;
    for (auto j : refSites) {
      if (pIsPostLTO && j.second)
        continue;

      if (first) {
        stream->indent(column - DecoratedName.size());
      } else {
        stream->indent(column);
      }
      first = false;

      *stream << j.first->getInput()->decoratedPath() << "\n";
    }
  }
  stream->flush();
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
    for (uint32_t I = 0; I < FV.endOffset - FV.startOffset; ++I)
      std::memcpy(Region.begin() + I + FV.startOffset,
                  Buf.data() + I % FillValueSize + StartIdx, 1);
  }
}

void GNULDBackend::fillValuesFromUser(llvm::FileOutputBuffer &pOutput) {
  if (!PaddingMap.size())
    return;

  eld::RegisterTimer T("Apply Fill Patterns", "Post Processing",
                       getConfig().getOptions().printTimingStats());

  for (auto &fsections : PaddingMap) {
    ELFSection *sec = fsections.first;
    MemoryRegion region =
        getFileOutputRegion(pOutput, sec->getOffset(), sec->getSize());
    if (sec->isNoBits())
      continue;
    fillRegion(region, fsections.second);
  }
}

eld::Expected<void>
GNULDBackend::postProcessing(llvm::FileOutputBuffer &pOutput) {
  fillValuesFromUser(pOutput);

  if (EhFrameHeaderFragment) {
    eld::RegisterTimer T("EhFrameHdr Emit", "Post Processing",
                         getConfig().getOptions().printTimingStats());
    MemoryRegion region =
        getFileOutputRegion(pOutput, 0, pOutput.getBufferSize());
    eld::Expected<void> expEmit =
        EhFrameHeaderFragment->emit(region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expEmit);
  }

  if (SFrameDataFragment) {
    eld::RegisterTimer T("SFrame Emit", "Post Processing",
                         getConfig().getOptions().printTimingStats());
    MemoryRegion region =
        getFileOutputRegion(pOutput, 0, pOutput.getBufferSize());
    eld::Expected<void> expEmit =
        SFrameDataFragment->emit(region, getModule(), getConfig());
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expEmit);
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
bool GNULDBackend::isSymbolPreemptible(const ResolveInfo &pSym) const {
  if (pSym.isDefine() && pSym.getBinding() == ResolveInfo::Local)
    return false;

  if (pSym.getVisibility() != ResolveInfo::Default && pSym.isUndef())
    return false;

  // Standard symbols like __ehdr_start will be defined by the linker
  // during layout if not already defined by the user. However, relocation
  // scanning happens before layout, so these symbols appear undefined at
  // this point.
  if (pSym.isUndef() && isStandardSymbol(pSym.getNameData())) {
    // The linker will define it locally during layout, so it's not preemptible
    return false;
  }

  // __start_SECTION/__stop_SECTION symbols are defined by the linker as
  // PROTECTED during layout. Relocation scanning happens before layout, so
  // they appear undefined here. Treat them as non-preemptible so the GOT
  // entry gets a RELATIVE relocation rather than GLOB_DAT.
  if (pSym.isUndef() && isSectionMagicSymbol(pSym.getNameData()))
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
  if (pSym.isWeakUndef()) {
    if (getConfig().getOptions().isPIE())
      return true;
    if (!getConfig().isStaticLink())
      return true;
    if (getConfig().isSharedLibraryOrPIE())
      return true;
    return false;
  }

  if (pSym.isDyn() || pSym.isUndef()) {
    if (getConfig().getOptions().isPIE())
      return true;
    if (getConfig().isStaticLink())
      return false;
    return true;
  }

  if (pSym.getOther() != ResolveInfo::Default)
    return false;

  // PIE also produces an ET_DYN file, but gold checks the "shared" option.
  if (getConfig().getOptions().isPIE())
    return false;

  if (!getConfig().isSharedLibraryOrPIE())
    return false;

  if (getConfig().getOptions().getBsymbolic())
    return false;

  if (getConfig().getOptions().getBsymbolicFunctions() && pSym.isDefine() &&
      pSym.getType() == ResolveInfo::Function)
    return false;

  if (pSym.isHidden())
    return false;

  // An IndirectFunc symbol (i.e., STT_GNU_IFUNC) always needs a plt entry
  if (pSym.getType() == ResolveInfo::IndirectFunc)
    return true;

  const auto VersionInfo = SymbolScopes.find(&pSym);
  if (VersionInfo != SymbolScopes.end() && !(VersionInfo->second->isGlobal()))
    return false;

  return true;
}

/// canIssueUndef- check if we can issue an undefined reference
bool GNULDBackend::canIssueUndef(const ResolveInfo *pSym) {
  // Expect all non-default visibility symbols in shared objects to
  // be defined within
  bool MagicSym = isSectionMagicSymbol(pSym->getNameData()) ||
                  isStandardSymbol(pSym->getNameData());

  // Visibility trumps --unresolved-symbols behavior. Dont check Unresolved
  // symbol policy here. Weak undefined symbols with hidden/protected visibility
  // are valid in shared objects — they resolve to 0 at runtime.
  if (!MagicSym && pSym->isUndef() && !pSym->isWeak() &&
      pSym->getVisibility() != ResolveInfo::Default &&
      getConfig().isSharedLibraryOrPIE())
    return true;

  if (pSym->isBitCode())
    return true;

  // Normal undefined symbol not found anywhere
  if (!MagicSym && pSym->isUndef() && !pSym->isDyn() && !pSym->isWeak() &&
      !pSym->isNull()) {
    bool IgnoreUndef =
        LinkModule.getLinker()->shouldIgnoreUndefine(pSym->isDyn());
    // If we are ignoring undefines, but the symbol visibility is not default
    // the linker still reports it which is insane.
    if (IgnoreUndef && pSym->getVisibility() != ResolveInfo::Default)
      return true;
    if (!IgnoreUndef || getConfig().getOptions().isNoUndefined())
      return true;
  }

  // Reference to a discarded section is not allowed
  if (pSym->getOutputSymbol()->hasFragRef()) {
    ELFSection *S = pSym->getOwningSection();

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
bool GNULDBackend::symbolNeedsDynRel(const ResolveInfo &pSym, bool pSymHasPLT,
                                     bool isAbsReloc) const {
  // an undefined reference in the executables should be statically
  // resolved to 0 and no need a dynamic relocation
  if (pSym.isUndef() && !pSym.isDyn() &&
      (getConfig().isNonPIEExecutable() || getConfig().isBinaryOutput()))
    return false;

  // An absolute symbol can be resolved directly if it is local,
  // non-preemptible (e.g. --defsym in a PIE link), or statically linked.
  if (pSym.isAbsolute() &&
      (pSym.getBinding() == ResolveInfo::Local || !isSymbolPreemptible(pSym) ||
       getConfig().isStaticLink()))
    return false;
  if (getConfig().isSharedLibraryOrPIE() && isAbsReloc)
    return true;
  if (getConfig().isSharedLibraryOrPIE() && !isAbsReloc &&
      pSym.getVisibility() == ResolveInfo::Hidden)
    return false;
  if (pSymHasPLT && ResolveInfo::Function == pSym.getType())
    return false;
  if (!getConfig().isSharedLibraryOrPIE() && pSymHasPLT)
    return false;
  if (pSym.isDyn() || pSym.isUndef() || isSymbolPreemptible(pSym))
    return true;

  return false;
}

/// symbolNeedsCopyReloc - return whether the symbol needs a copy relocation
bool GNULDBackend::symbolNeedsCopyReloc(const Relocation &pReloc,
                                        const ResolveInfo &pSym) const {
  // only the reference from dynamic executable to non-function symbol in
  // the dynamic objects may need copy relocation
  if (getConfig().isSharedLibraryOrPIE() || !pSym.isDyn() ||
      pSym.getType() == ResolveInfo::Function || pSym.getSize() == 0)
    return false;

  // TODO: Is this check necessary?
  // if relocation target place is readonly, a copy relocation is needed
  uint32_t flag = pReloc.getTargetRef()->getOutputELFSection()->getFlags();
  if (0 == (flag & llvm::ELF::SHF_WRITE))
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
  llvm::StringRef entryName = getEntry();
  if (!string::isValidCIdentifier(entryName))
    return nullptr;
  const LDSymbol *entrySymbol =
      getModule().getNamePool().findSymbol(entryName.str());
  if (entrySymbol && entrySymbol->getResolveInfo() &&
      !entrySymbol->getResolveInfo()->isDefine())
    return nullptr;
  return entrySymbol;
}

bool GNULDBackend::isTargetReadOnly(const ELFSection &input) const {
  if (!input.isAlloc() || input.isWritable())
    return false;

  assert(input.getOutputELFSection());
  if (input.getOutputELFSection()->isWritable())
    return false;

  assert(input.getOutputSection());
  for (const RuleContainer *rule : *input.getOutputSection()) {
    if (rule->getSection()->isWritable())
      return false;
    for (const ELFSection *matched : rule->getMatchedInputSections())
      if (matched->isWritable())
        return false;
  }
  return true;
}

void GNULDBackend::checkAndSetHasTextRel(const ELFSection &pSection) {
  if (HasTextRel)
    return;

  // if the target section of the dynamic relocation is ALLOCATE but is not
  // writable, than we should set DF_TEXTREL
  HasTextRel = isTargetReadOnly(pSection);
}

bool GNULDBackend::isRelativeReloc(const Relocation *R) const {
  return R->getType() ==
         llvm::object::getELFRelativeRelocationType(getInfo().machine());
}

/// sortRelocation - sort the dynamic relocations to let dynamic linker
/// process relocations more efficiently
void GNULDBackend::sortRelocation(ELFSection &pSection) {
  if (!getConfig().getOptions().hasCombReloc())
    return;

  if (pSection.getKind() != LinkerSectionKind::DynamicRelocation)
    return;

  if ((pSection.getName() != ".rel.dyn") && (pSection.getName() != ".rela.dyn"))
    return;

  std::sort(pSection.getRelocations().begin(), pSection.getRelocations().end(),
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
                size_t symIdxX =
                    getDynSymbolIdx(X->getSymInfo()->getOutputSymbol());
                size_t symIdxY =
                    getDynSymbolIdx(Y->getSymInfo()->getOutputSymbol());
                if (symIdxX < symIdxY)
                  return true;
                if (symIdxX > symIdxY)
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

uint64_t GNULDBackend::getTombstoneValue(const Relocation *R) const {
  if (auto Value = lookupTombstoneOverride(R))
    return *Value;
  return getDefaultTombstoneValue(R);
}

bool GNULDBackend::maySkipRelocProcessing(Relocation *pReloc) const {
  auto canSkip = [&](Relocation *relocation) -> bool {
    const ResolveInfo *info = relocation->getSymInfo();
    // bypass the reloc if the section where it sits will be discarded.
    const auto *OwningSection =
        relocation->getTargetRef()->getFragment()->getOwningSection();
    if (OwningSection->isIgnore())
      return true;

    // bypass the reloc if the section where it sits will be discarded.
    if (OwningSection->isDiscard())
      return true;

    // Symbols ignored should not be looked into.
    const auto *OutSym = info->getOutputSymbol();
    if (OutSym->shouldIgnore())
      return true;

    if (const FragmentRef *OutFrag = OutSym->getFragRef())
      if (OutFrag->isDiscard() ||
          (OutSym->hasFragRef() &&
           (OutFrag->getFragment()->getOwningSection()->isIgnore() ||
            OutFrag->getFragment()->getOwningSection()->isDiscard()))) {
        if (!shouldIgnoreDiscardedRelocationsFromSection(*OwningSection) &&
            !lookupTombstoneOverride(relocation)) {
          // ld also reports the name and file of the discarded section. We
          // don't have this information because such sections are not loaded,
          // there are no fragments, and resolve info points to a discard
          // fragment instead.
          getConfig().raise(Diag::error_referenced_discarded_section)
              << info->getDecoratedName(
                     getConfig().getOptions().shouldDemangle())
              << OwningSection->getName()
              << OwningSection->getInputFile()->getInput()->decoratedPath();
        }
        return true;
      }
    return false;
  };
  return canSkip(pReloc);
}

bool GNULDBackend::relax() {
  bool finished = false;
  int iteration = 0;

  // Create file header and program header
  createFileHeader();
  createProgramHeader();

  while (!finished) {
    auto start = std::chrono::steady_clock::now();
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
      mayBeRelax(iteration, finished);
    }

    if (!getConfig().getDiagEngine()->diagnose()) {
      if (LinkModule.getPrinter()->isVerbose())
        getConfig().raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    auto end = std::chrono::steady_clock::now();
    if (LinkModule.getPrinter()->allStats())
      getConfig().raise(Diag::layout_stats)
          << iteration
          << (int)std::chrono::duration<double, std::milli>(end - start)
                 .count();
    iteration++;
  }

  // Commit any relaxation edits a backend deferred instead of applying
  // eagerly; layout above already accounted for their effect. A backend
  // that rolls an edit back mid-settle asks for another round by leaving
  // pFinished false, and we recompute program headers before calling it
  // again.
  bool postRelaxFinished = false;
  while (!postRelaxFinished) {
    postRelaxFinished = true;
    postRelax(postRelaxFinished);
    if (!postRelaxFinished)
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

void GNULDBackend::evaluateBeforeSectionsAssignments(bool evaluateAsserts) {
  for (auto &assign : LinkModule.getScript().getAssignments()) {
    // Only evaluate BeforeSections assignments here.
    // AfterSections and AfterOutputSection assignments are evaluated
    // per-OutputSectionEntry in evaluatePostOutputSectionAssignments().
    if (assign->getLevel() != Assignment::BeforeSections)
      continue;
    if (shouldskipAssert(assign)) {
      if (LinkModule.getPrinter()->isVerbose()) {
        std::string expressionStr;
        llvm::raw_string_ostream SS(expressionStr);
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
        std::string expressionStr;
        llvm::raw_string_ostream SS(expressionStr);
        a->dumpMap(SS, false, false);
        getConfig().raise(Diag::skipping_executed_asserts) << SS.str();
      }
      continue;
    }
    if (LinkModule.getPrinter()->isVerbose()) {
      std::string expressionStr;
      llvm::raw_string_ostream SS(expressionStr);
      a->dumpMap(SS, false, false);
      getConfig().raise(Diag::executing_assert_after_layout) << SS.str();
    }
    a->assign(LinkModule, getConfig(), nullptr);
  }
}

void GNULDBackend::mayWarnSection(ELFSection *sect) const {
  llvm::StringRef sectionName = sect->getName();
  // If the section has some sort of flag, no need to worry.
  if (sect->getFlags() != 0)
    return;
  bool raiseWarn = llvm::StringSwitch<bool>(sectionName)
                       .StartsWith(".text", true)
                       .StartsWith(".rodata", true)
                       .StartsWith(".data", true)
                       .StartsWith(".bss", true)
                       .Default(false);
  if (!raiseWarn)
    return;
  getConfig().raise(Diag::section_does_not_have_proper_permissions)
      << sectionName << sect->getInputFile()->getInput()->decoratedPath();
}

/// defineSymbolforCopyReloc
/// For a symbol needing copy relocation, define a copy symbol in the BSS
/// section and all other reference to this symbol should refer to this
/// copy.
/// @note This is executed at `scan relocation' stage.
LDSymbol &GNULDBackend::defineSymbolforCopyReloc(eld::IRBuilder &pBuilder,
                                                 ResolveInfo *pSym,
                                                 ResolveInfo *origSym) {

  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  ResolveInfo *curSym = pSym;
  ResolveInfo *aliasSym = pSym->getAlias();

  eld::RegisterTimer T("Define Symbol for COPY Reloc", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  // If the alias symbol and the aliasee are from different input files,
  // they are not really aliases.
  if (aliasSym &&
      (aliasSym->getResolvedOrigin() != curSym->getResolvedOrigin())) {
    aliasSym = nullptr;
    pSym->setAlias(nullptr);
  }

  // If the alias has a fragment already, just use the fragment from the alias
  // symbol.
  if (aliasSym && aliasSym->getOutputSymbol() &&
      aliasSym->getOutputSymbol()->hasFragRef()) {
    LDSymbol *cpy_sym =
        pBuilder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
            pSym->getResolvedOrigin(), pSym->getNameData(),
            (ResolveInfo::Type)pSym->getType(), ResolveInfo::Define,
            ResolveInfo::Global,
            pSym->getSize(), // size
            0x0,             // value
            aliasSym->getOutputSymbol()->getFragRef(),
            (ResolveInfo::Visibility)pSym->getOther());
    cpy_sym->setShouldIgnore(false);
    return *cpy_sym;
  }

  // If the alias symbol doesn't have a fragment, first create a fragment for
  // the alias.
  if (aliasSym && aliasSym->getOutputSymbol() &&
      !aliasSym->getOutputSymbol()->hasFragRef())
    pSym = aliasSym;

  // Create a unique section for each copy relocation symbol.
  ELFSection *copyRelocSect = LinkModule.createInternalSection(
      Module::InternalInputType::CopyRelocSymbols, LinkerSectionKind::Internal,
      ".dynbss." + origSym->getName().str(), llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 1);

  uint32_t SecAlign =
      llvm::dyn_cast<eld::ELFFileBase>(origSym->getResolvedOrigin())
          ->getELFSection(origSym->getOutputSymbol()->getSectionIndex())
          ->getAddrAlign();
  int TrailingZeros =
      std::min(llvm::countr_zero(SecAlign),
               llvm::countr_zero(origSym->getOutputSymbol()->getValue()));
  uint32_t addralign = 1U << TrailingZeros;

  // allocate space in BSS for the copy symbol
  Fragment *frag = make<FillFragment>(getModule(), 0x0, pSym->getSize(),
                                      copyRelocSect, addralign);
  copyRelocSect->addFragmentAndUpdateSize(frag);
  if (layoutInfo)
    layoutInfo->recordFragment(copyRelocSect->getInputFile(), copyRelocSect,
                               frag);

  // change symbol binding to Global if it's a weak symbol
  ResolveInfo::Binding binding = (ResolveInfo::Binding)pSym->getBinding();
  if (binding == ResolveInfo::Weak)
    binding = ResolveInfo::Global;

  // Define the copy symbol in the bss section and resolve it
  LDSymbol *cpy_sym = pBuilder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      pSym->getResolvedOrigin(), pSym->getNameData(),
      (ResolveInfo::Type)pSym->getType(), ResolveInfo::Define, binding,
      pSym->getSize(), // size
      0x0,             // value
      make<FragmentRef>(*frag, 0x0), (ResolveInfo::Visibility)pSym->getOther());

  cpy_sym->setShouldIgnore(false);

  if ((curSym != pSym) && aliasSym && aliasSym->getOutputSymbol() &&
      aliasSym->getOutputSymbol()->hasFragRef()) {
    LDSymbol *new_cur_sym =
        pBuilder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
            curSym->getResolvedOrigin(), curSym->getNameData(),
            (ResolveInfo::Type)curSym->getType(), ResolveInfo::Define,
            ResolveInfo::Global,
            curSym->getSize(), // size
            0x0,               // value
            aliasSym->getOutputSymbol()->getFragRef(),
            (ResolveInfo::Visibility)curSym->getOther());
    new_cur_sym->setShouldIgnore(false);
    return *new_cur_sym;
  }
  return *cpy_sym;
}

bool GNULDBackend::checkBssMixing(const ELFSegment &Seg) const {
  const ELFSection *bssSect = nullptr;
  for (const OutputSectionEntry *O : Seg) {
    const ELFSection *cur = O->getSection();
    bool isCurSectionNoLoad =
        O->getProlog().getType() == OutputSectDesc::NOLOAD;
    bool isCurBSS = cur->isNoBits() || isCurSectionNoLoad;
    bool isTLS = cur->isTLS();
    // Skip .tbss for PT_LOAD and GNU_RELRO as it is not really a section.
    if (isTLS && isCurBSS &&
        (Seg.getType() == llvm::ELF::PT_LOAD ||
         Seg.getType() == llvm::ELF::PT_GNU_RELRO))
      continue;
    // If the section is not bss and the size is more than 0
    if (!cur->getSize())
      continue;
    if (bssSect) {
      if (!isCurSectionNoLoad && !Seg.isNoneSegment() &&
          handleBSS(bssSect, cur)) {
        getConfig().raise(Diag::err_mix_bss_section)
            << cur->getName() << bssSect->getName();
        return false;
      }
    } else if (isCurBSS) {
      if (isCurSectionNoLoad)
        break;
      bssSect = cur;
    }
  }
  return true;
}

// Assign offsets.
bool GNULDBackend::assignOffsets(uint64_t offset) {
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
      outEnd = script.getSectionMap().getOutputSections().end();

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
    while (out != outEnd) {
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

  int64_t BeginOffset = offset;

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

  for (auto &nonAllocSect : NonAllocSections) {
    ELFSection *cur = nonAllocSect->getSection();
    if (prev) {
      if (prev->isNoBits())
        offset = prev->getOffset();
      else
        offset = prev->getOffset() + prev->getSize();
    }
    alignAddress((uint64_t &)offset, cur->getAddrAlign());
    cur->setOffset(offset);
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
  for (auto &sec : NoLoadSections) {
    auto &Segments = getSegmentsForSection(sec->getOutputSection());
    // Only set the offset to NOLOAD sections mapped to NOLOAD segments to 0.
    bool isLoadSegment = true;
    for (auto &S : Segments) {
      if (!S->isLoadSegment())
        isLoadSegment = false;
    }
    if (!isLoadSegment)
      sec->setOffset(0);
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
    LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
    ObjectBuilder builder(getConfig(), LinkModule);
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

      if (layoutInfo)
        layoutInfo->recordPlugin(S, O->getProlog().getPlugin());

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
        eld::Expected<void> expWrite =
            Writer->writeRegion(Cur->getSection(), mr);
        if (!expWrite) {
          getConfig().raiseDiagEntry(std::move(expWrite.error()));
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
        Fragment *frag = make<RegionFragment>(
            llvm::StringRef(reinterpret_cast<const char *>(M.Data), M.Size),
            OutputSection, Fragment::Type::Region);
        N->addFragmentAndUpdateSize(frag);
        frag->setOwningSection(N);
        frag->setAlignment(M.Alignment);
        frag->setOffset(Offset);
        Offset = frag->getOffset(getConfig().getDiagEngine()) + frag->getSize();
      }
      if (!MatchSections && (Offset > S->getSize()))
        getConfig().raise(Diag::plugin_returned_blocks_more_than_input_size)
            << N->GetName() << Offset << S->getSize();
      OutputSection->setSize(Offset);

      if (!MatchSections) {
        ELFSection *DefaultRuleSection = O->getLastRule()->getSection();
        for (auto &P : PluginSections)
          builder.moveSection(P, DefaultRuleSection);
      }
    }

    CleanupPlugins(OList);

    if (!MatchSections) {
      return true;
    }

    std::set<OutputSectionEntry *> OutputSectionSet;

    InputFile *input =
        LinkModule.getInternalInput(Module::InternalInputType::Plugin);

    bool hasError = false;

    for (auto &sec : PluginSections) {
      // Hash of all the required things for Match.
      uint64_t inputFileHash = input->getInput()->getRuleMatchingPathHash();
      uint64_t nameHash = input->getInput()->getArchiveMemberNameHash();
      uint64_t inputSectionHash = sec->getSectionNameHash();
      SectionMap::mapping pair = LinkModule.getScript().getSectionMap().findIn(
          LinkModule.getScript().getSectionMap().getOutputSections().begin(),
          input->getInput()->getRuleMatchingPath(), *sec, false,
          input->getInput()->getName(), inputSectionHash, inputFileHash,
          nameHash);
      if (!pair.first) {
        getConfig().raise(Diag::cannot_find_output_section_for_input)
            << sec->getName();
        hasError = true;
        continue;
      }
      sec->setOutputSection(pair.first);
      if (IsSectionTracingRequested &&
          getConfig().getOptions().traceSection(sec))
        getConfig().raise(Diag::section_mapping_info)
            << sec->getDecoratedName(getConfig().getOptions())
            << pair.first->getSection()->getDecoratedName(
                   getConfig().getOptions());
      sec->setMatchedLinkerScriptRule(pair.second);
      builder.moveSection(sec, pair.second->getSection());
      OutputSectionSet.insert(pair.first);
    }

    // If there have been no sections that matched
    if (hasError)
      return false;

    for (auto &O : OutputSectionSet) {
      O->getSection()->setType(llvm::ELF::SHT_PROGBITS);
      LinkModule.getLinker()->getObjLinker()->createOutputSection(builder, O,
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

LDSymbol *GNULDBackend::canProvideSymbol(ResolveInfo *rsym) {
  if (rsym->isBitCode())
    return nullptr;
  return canProvideSymbol(rsym->getNameData());
}

LDSymbol *GNULDBackend::canProvideSymbol(llvm::StringRef symName) {
  uint64_t symVal = 0x0;
  ResolveInfo::Type resolverType = ResolveInfo::NoType;
  ResolveInfo::Visibility V = ResolveInfo::Default;
  InputFile *file = nullptr;
  auto P = ProvideMap.find(symName.str());
  auto PSymDef = SymDefProvideMap.find(symName);
  bool isPSymDef = PSymDef != SymDefProvideMap.end();
  if (P != ProvideMap.end()) {
    if (P->second->isProvideHidden())
      V = ResolveInfo::Hidden;
    resolverType = ResolveInfo::NoType;
    file = P->second->getInputFileInContext();
    if (!file) {
      getConfig().raise(Diag::internal_error_script_symbol_missing_context)
          << symName;
      return nullptr;
    }
    P->second->setUsed(true);
  } else if (isPSymDef) {
    resolverType = std::get<0>(PSymDef->second);
    symVal = std::get<1>(PSymDef->second);
    file = std::get<2>(PSymDef->second);
  } else
    return nullptr;

  LDSymbol *provided_sym =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              file, symName.str(), resolverType, ResolveInfo::Define,
              ResolveInfo::Absolute,
              0x0,                 // size
              symVal,              // value
              FragmentRef::null(), // FragRef
              V, /* isPostLTOPhase */ false, /* isBitCode */ false);
  if (provided_sym != nullptr) {
    provided_sym->setShouldIgnore(false);
    provided_sym->setScriptDefined();
    if (P != ProvideMap.end())
      P->second->getExpression()->recordSegmentStarts();
    if (isPSymDef && ((getConfig().getOptions().isSymbolTracingRequested() &&
                       getConfig().getOptions().traceSymbol(
                           *(provided_sym->getResolveInfo()))) ||
                      LinkModule.getPrinter()->traceSymDef()))
      getConfig().raise(Diag::note_resolving_from_provide_symdef_file)
          << symName << file->getInput()->decoratedPath();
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
  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  if (layoutInfo)
    layoutInfo->recordFragment(F->getOwningSection()->getInputFile(),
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
    if (layoutInfo)
      layoutInfo->recordFragment(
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
  if (layoutInfo)
    layoutInfo->recordFragment(
        CmdLineFragment->getOwningSection()->getInputFile(),
        CmdLineFragment->getOwningSection(), CmdLineFragment);
}

bool GNULDBackend::addPhdrsIfNeeded(void) {
  eld::RegisterTimer T("Add Phdrs", "Perform Layout",
                       getConfig().getOptions().printTimingStats());
  bool hasFileHdrOrPhdr = false;
  std::optional<PhdrSpec> firstPTLOAD;

  // Check if the PHDR command lists FILEHDR/PHDR to be
  for (auto &Phdr : LinkModule.getScript().getPhdrList()) {
    if (Phdr->getPhdrSpec().hasFileHdr() || Phdr->getPhdrSpec().hasPhdr())
      hasFileHdrOrPhdr = true;
    if (Phdr->getPhdrSpec().getType() == llvm::ELF::PT_PHDR)
      continue;
    // If the PHDR or FILEHDR is part of the following PT_LOAD and not the first
    // PT_LOAD, its an error.
    if ((Phdr->getPhdrSpec().getType() == llvm::ELF::PT_LOAD) &&
        (Phdr->getPhdrSpec().hasFileHdr() || Phdr->getPhdrSpec().hasPhdr())) {
      if (firstPTLOAD &&
          (!firstPTLOAD->hasFileHdr() || !firstPTLOAD->hasPhdr())) {
        getConfig().raise(Diag::first_pt_load_doesnot_have_phdr);
        return false;
      }
    }
    if (!firstPTLOAD && Phdr->getPhdrSpec().getType() == llvm::ELF::PT_LOAD)
      firstPTLOAD = Phdr->getPhdrSpec();
  }

  if (!hasFileHdrOrPhdr)
    return true;

  //
  // Check if file header or program header is requested
  //
  bool hasFileHdr = false;
  bool hasPhdr = false;

  for (auto &Phdr : LinkModule.getScript().getPhdrList()) {
    if (Phdr->getPhdrSpec().hasFileHdr())
      hasFileHdr = true;
    if (Phdr->getPhdrSpec().hasPhdr())
      hasPhdr = true;
  }

  // If FILEHDR is requested, lets add the file hader.
  if (hasFileHdr)
    setNeedEhdr();

  // Add the program header even if only file header is requested. If we dont do
  // this, sections would start right from end of the file header, which is
  // totally wrong.
  if (hasFileHdr || hasPhdr)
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
  ResolveInfo *info = GOTSymbol->getResolveInfo();
  if (!info->getOutputSymbol()->hasFragRef())
    return info->getOutputSymbol()->getValue();
  FragmentRef *fragRef = info->getOutputSymbol()->getFragRef();
  ELFSection *section = fragRef->getOutputELFSection();
  return (fragRef->getOutputOffset(LinkModule, getConfig()) +
          section->getAddr());
}

std::string
GNULDBackend::getCommonSymbolName(const CommonELFSection *commonSection) const {
  llvm::StringRef sectionName = commonSection->getName();
  if (sectionName.starts_with("COMMON."))
    return sectionName.substr(llvm::StringRef("COMMON.").size()).str();
  std::vector<std::string> smallSizes = {"1", "2", "4", "8"};
  for (const std::string &size : smallSizes) {
    std::string commonPrefix = std::string(".scommon.") + size + ".";
    llvm::StringRef commonPrefixRef(commonPrefix);
    if (sectionName.starts_with(commonPrefixRef))
      return sectionName.substr(commonPrefixRef.size()).str();
  }
  llvm_unreachable("Invalid CommonELFSection name!");
}

LDSymbol *
GNULDBackend::getCommonSymbol(const CommonELFSection *commonSection) const {
  std::string commonSymbolName = getCommonSymbolName(commonSection);
  LDSymbol *commonSymbol =
      LinkModule.getNamePool().findSymbol(commonSymbolName);
  ASSERT(commonSymbol,
         "Missing common symbol!!. Each CommonELFSection should have a "
         "corresponding common symbol.");
  return commonSymbol;
}

uint64_t GNULDBackend::getImageStartVMA() const {
  assert(InitialImageVMA.has_value());
  return InitialImageVMA.value();
}

bool GNULDBackend::checkForLinkerScriptPhdrErrors() const {
  LinkerScript &ldscript = LinkModule.getScript();
  SectionMap::OutputSectionEntryDescList::iterator out,
      outBegin = ldscript.getSectionMap().getOutputSections().begin(),
      outEnd = ldscript.getSectionMap().getOutputSections().end();
  bool hasError = false;
  for (out = outBegin; out != outEnd; ++out) {
    OutputSectionEntry *cur = (*out);
    bool isCurAllocSection =
        (cur->getSection()->getFlags() & llvm::ELF::SHF_ALLOC);
    if (!isCurAllocSection)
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
      hasError = true;
      getConfig().raise(Diag::loadable_section_not_in_load_segment)
          << cur->getName();
    }
  }

  hasError = hasError || !getConfig().getDiagEngine()->diagnose();
  return hasError;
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
  bool linkerScriptHasMemoryCommand = LinkModule.getScript().hasMemoryCommand();

  if (!linkerScriptHasMemoryCommand)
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

bool GNULDBackend::isProvideSymBeingUsed(const Assignment *provideCmd) const {
  return provideCmd->isUsed();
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
GNULDBackend::finalizeAndEmitBuildID(llvm::FileOutputBuffer &buffer) {
  if (!BuildIDNote)
    return eld::Expected<void>();
  auto E = BuildIDNote->finalizeBuildID(buffer.getBufferStart(),
                                        buffer.getBufferSize());
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
  auto region = getFileOutputRegion(
      buffer, BuildIDSection->getOutputELFSection()->getOffset(),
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
  ELFSegment *phdrSeg =
      getELFSegmentTable().find(llvm::ELF::PT_PHDR, llvm::ELF::PF_R, 0x0);
  if (!isPhdrNeeded()) {
    if (phdrSeg) {
      OutputSectionEntry *PhdrOutputSection = eld::make<OutputSectionEntry>(
          &LinkModule.getScript().getSectionMap(), getPhdr());
      phdrSeg->append(PhdrOutputSection);
      phdrSeg->updateFlag(getSegmentFlag(getPhdr()->getFlags()));
      phdrSeg->setAlign(getPhdr()->getAddrAlign());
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
  if (phdrSeg) {
    phdrSeg->append(getPhdr()->getOutputSection());
    phdrSeg->updateFlag(getSegmentFlag(getPhdr()->getFlags()));
    phdrSeg->setAlign(getPhdr()->getAddrAlign());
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

  bool isEhdrInLoadSegment =
      (getEhdr()->getOutputSection() &&
       isOutputSectionInLoadSegment(getEhdr()->getOutputSection()));
  bool isPhdrInLoadSegment =
      (getPhdr()->getOutputSection() &&
       isOutputSectionInLoadSegment(getPhdr()->getOutputSection()));

  if (!isEhdrInLoadSegment && !isPhdrInLoadSegment) {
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
  ELFSection *firstTLS = nullptr;
  bool seenTLS = false;
  bool lastSectTLS = false;
  uint32_t MaxAlignment = 1;
  SectionMap::OutputSectionEntryDescList::iterator out, outBegin, outEnd;
  outBegin = LinkModule.getScript().getSectionMap().getOutputSections().begin();
  outEnd = LinkModule.getScript().getSectionMap().getOutputSections().end();
  out = outBegin;
  while (out != outEnd) {
    auto sec = (*out)->getSection();
    if (!sec->getSize()) {
      out++;
      continue;
    }
    if (sec->isTLS()) {
      if (seenTLS && !lastSectTLS) {
        getConfig().raise(Diag::non_contiguous_TLS)
            << firstTLS->getName() << sec->getName();
      }
      if (!firstTLS)
        firstTLS = sec;
      lastSectTLS = true;
      seenTLS = true;
    } else {
      lastSectTLS = false;
    }
    if (lastSectTLS && MaxAlignment < sec->getAddrAlign())
      MaxAlignment = sec->getAddrAlign();
    out++;
  }
  if (firstTLS)
    firstTLS->setAddrAlign(MaxAlignment);
  return seenTLS;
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
  bool shouldTraceSymbolVersioning =
      LinkModule.getPrinter()->traceSymbolVersioning();
  if (shouldTraceSymbolVersioning)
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
  uint16_t defaultVersionID = llvm::ELF::VER_NDX_GLOBAL;

  setSymbolVersionID(DynamicSymbols[0], llvm::ELF::VER_NDX_LOCAL);
  if (shouldTraceSymbolVersioning)
    getConfig().raise(Diag::trace_symbol_to_output_version_id)
        << DynamicSymbols[0]->getNameData() << llvm::ELF::VER_NDX_LOCAL;
  // First, assign default version to any symbol without an explicit one.
  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    if (!getSymbolVersionID(R)) {
      setSymbolVersionID(R, defaultVersionID);
      if (shouldTraceSymbolVersioning)
        getConfig().raise(Diag::trace_symbol_to_output_version_id)
            << R->getNameData() << defaultVersionID;
    }
  }

  // For output-defined symbols with explicit version suffix foo@VER or
  // foo@@VER, assign the version index based on version node names.
  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    if (llvm::isa<ELFDynObjectFile>(R->getResolvedOrigin()) || R->isUndef())
      continue;
    std::string FullName = R->getName().str();
    bool isDefaultVersionSymbol = false;
    uint16_t VernID = 0;
    VersionSymbol *VernSymbol = getSymbolScope(R);
    auto Pos = FullName.find('@');
    if (!VernSymbol || !R->getVersionName().empty()) {
      llvm::StringRef VerName = R->getVersionName();
      auto it = VerNameToID.find(VerName.str());
      ASSERT(it != VerNameToID.end(), "We should not reach here if the link "
                                      "contains symbols with invalid versions");
      VernID = it->second;
    } else {
      VersionScriptNode *VSN = VernSymbol->getBlock()->getNode();
      llvm::StringRef VerName = (VSN->isAnonymous() ? "" : VSN->getName());
      auto it = VerNameToID.find(VerName.str());
      ASSERT(it != VerNameToID.end(), "Map must contain the entry!");
      VernID = it->second;
    }

    isDefaultVersionSymbol =
        (Pos == std::string::npos) || R->isDefaultVersion();

    if (!isDefaultVersionSymbol)
      VernID |= llvm::ELF::VERSYM_HIDDEN;
    setSymbolVersionID(R, VernID);
    if (shouldTraceSymbolVersioning)
      getConfig().raise(Diag::trace_symbol_to_output_version_id)
          << R->getNameData() << (VernID & ~llvm::ELF::VERSYM_HIDDEN);
  }

  for (std::size_t i = 1, e = DynamicSymbols.size(); i < e; ++i) {
    ResolveInfo *R = DynamicSymbols[i];
    ELFDynObjectFile *DynObjFile =
        llvm::dyn_cast<ELFDynObjectFile>(R->getResolvedOrigin());
    if (!DynObjFile)
      continue;
    LDSymbol *sym = R->getOutputSymbol();
    ASSERT(sym, "Must not be null!");
    if (R->isUndef())
      continue;
    if (!DynObjFile->hasSymbolVersioningInfo())
      continue;
    uint16_t InputVersionID =
        DynObjFile->getSymbolVersionID(sym->getSymbolIndex());
    if (InputVersionID == llvm::ELF::VER_NDX_LOCAL ||
        InputVersionID == llvm::ELF::VER_NDX_GLOBAL)
      continue;
    auto VernAuxID = DynObjFile->getOutputVernAuxID(InputVersionID);
    if (VernAuxID == 0) {
      VernAuxID = NextVerID++;
      DynObjFile->setOutputVernAuxID(InputVersionID, VernAuxID);
    }
    setSymbolVersionID(R, VernAuxID);
    if (shouldTraceSymbolVersioning)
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
  bool hasError = false;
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
      hasError = true;
    } else if (!DefinedVersions.contains(VerName)) {
      if (!getConfig().isBuildingExecutable()) {
        getConfig().raise(Diag::error_missing_version_node)
            << origin->getInput()->decoratedPath() << R->getNonVersionedName()
            << VerName;
        hasError = true;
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
  return !hasError;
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
