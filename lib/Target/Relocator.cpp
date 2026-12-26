//===- Relocator.cpp-------------------------------------------------------===//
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
#include "eld/Target/Relocator.h"
#include "eld/Config/Config.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Fragment/MergeDataFragment.h"
#include "eld/Fragment/MergeStringFragment.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/SymbolResolver/SymbolInfo.h"
#include "eld/Target/ELFSegmentFactory.h"
#include <sstream>

using namespace eld;

void Relocator::initScanRelocations() {
  const auto &Inputs = getModule().getObjectList();
  DeferredRelocations.clear();
  DeferredRelocations.resize(Inputs.size());
  for (size_t I = 0; I != Inputs.size(); ++I) {
    const auto *ObjFile = llvm::dyn_cast<ELFObjectFile>(Inputs[I]);
    if (!ObjFile)
      continue;
    auto &Sections = DeferredRelocations[I].Sections;
    Sections.reserve(ObjFile->getRelocationSections().size());
    for (ELFSection *Rs : ObjFile->getRelocationSections())
      Sections.push_back({Rs->getLink(), {}});
  }
}

void Relocator::diagnoseUnsupportedReloc(const Relocation &Reloc,
                                         const ELFSection &Section,
                                         const InputFile &Input) const {
  getConfig().raise(Diag::unsupported_reloc)
      << Reloc.getType() << Section.getDecoratedName(getConfig().getOptions())
      << Input.getInput()->decoratedPath();
  getModule().setFailure(true);
}

bool Relocator::canIssueUndefRef(ResolveInfo *Sym) {
  return getTarget().canIssueUndef(Sym);
}

bool Relocator::scanRelocationPrologue(Relocation &Reloc, ELFSection &Section,
                                       InputFile &Input) {
  if (getConfig().isLinkPartial())
    return false;

  // TODO: phase 1 runs concurrently, so the order in which these diagnostics
  // interleave between input files is not deterministic.
  if (!isRelocSupported(Reloc)) {
    diagnoseUnsupportedReloc(Reloc, Section, Input);
    return false;
  }

  if (!checkPICRelocSupported(Reloc))
    return false;

  ResolveInfo *Sym = Reloc.getSymInfo();
  assert(nullptr != Sym &&
         "ResolveInfo of relocation not set while scanRelocation");

  if (getModule().getPrinter()->traceReloc()) {
    std::string RelocName = getName(Reloc.getType());
    if (getConfig().getOptions().traceReloc(RelocName))
      getConfig().raise(Diag::reloc_trace) << RelocName << Sym->getNameData()
                                           << Input.getInput()->decoratedPath();
  }

  // Report an undefined reference for the relocation target symbol.
  if ((Sym->isUndef() || Sym->isBitCode()) && canIssueUndefRef(Sym)) {
    std::lock_guard<std::mutex> RelocGuard(RelocationMutex);
    if (Sym->getVisibility() != ResolveInfo::Default)
      issueInvisibleRef(Reloc, Input);
    issueUndefRef(Reloc, Input, &Section);
  }

  ELFSection *LinkedSection = Section.getLink();
  if (!LinkedSection->isAlloc()) {
    scanNonAllocReloc(Reloc, Section);
    return false;
  }

  return true;
}

void Relocator::scanRelocation(Relocation &Reloc, ELFSection &Section,
                               InputFile &Input, CopyRelocs &CopyRelocSet) {
  if (!scanRelocationPrologue(Reloc, Section, Input))
    return;
  scanDeferredRelocation(Input, Reloc, *Section.getLink(), CopyRelocSet);
}

void Relocator::scanRelocationParallel(Relocation &Reloc, ELFSection &Section,
                                       InputFile &Input, size_t InputIndex,
                                       size_t SectIndex, size_t RelocIndex) {
  if (!scanRelocationPrologue(Reloc, Section, Input))
    return;

  ELFSection *LinkedSection = Section.getLink();
  if (!needsSerialScan(Reloc, *LinkedSection))
    return;

  ASSERT(InputIndex < DeferredRelocations.size(),
         "input index " + std::to_string(InputIndex) + " (" +
             Input.getInput()->decoratedPath() +
             ") missing from scan bookkeeping");
  ASSERT(SectIndex < DeferredRelocations[InputIndex].Sections.size(),
         "section index " + std::to_string(SectIndex) +
             " missing from scan "
             "bookkeeping for " +
             Input.getInput()->decoratedPath());
  DeferredSection &Deferred =
      DeferredRelocations[InputIndex].Sections[SectIndex];
  ASSERT(Deferred.Section == LinkedSection,
         "relocation section order changed during parallel scan");
  if (!Deferred.Ranges.empty() && Deferred.Ranges.back().End == RelocIndex) {
    ++Deferred.Ranges.back().End;
  } else {
    Deferred.Ranges.push_back({RelocIndex, RelocIndex + 1});
  }
}

void Relocator::scanDeferredRelocations(CopyRelocs &CopyRelocSet) {
  const auto &Inputs = getModule().getObjectList();
  for (size_t I = 0; I != Inputs.size(); ++I) {
    for (const DeferredSection &Deferred : DeferredRelocations[I].Sections) {
      if (Deferred.Ranges.empty())
        continue;
      auto Relocations = Deferred.Section->getRelocations();
      for (const DeferredRange &Range : Deferred.Ranges) {
        ASSERT(Range.End <= Deferred.Section->getRelocationCount(),
               "deferred relocation range exceeds section size");
        for (size_t J = Range.Begin; J != Range.End; ++J)
          scanDeferredRelocation(*Inputs[I], **(Relocations.begin() + J),
                                 *Deferred.Section, CopyRelocSet);
      }
    }
  }
  DeferredRelocations.clear();
}

//===----------------------------------------------------------------------===//
// Relocator
//===----------------------------------------------------------------------===//
void Relocator::partialScanRelocation(Relocation &Reloc,
                                      const ELFSection &Section) {
  // if we meet a section symbol
  if (Reloc.getSymInfo()->getType() == ResolveInfo::Section) {
    LDSymbol *InputSym = Reloc.getSymInfo()->getOutputSymbol();

    // 1. update the relocation target offset
    assert(InputSym->hasFragRef());
    uint64_t Offset =
        InputSym->getFragRef()->getOutputOffset(getModule(), getConfig());
    Reloc.getTarget() += Offset;

    // 2. get output section symbol
    // get the output ELFSection which the symbol defined in
    ELFSection *out_sect = InputSym->getFragRef()->getOutputELFSection();
    ResolveInfo *SymInfo = getModule().getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    Reloc.setSymInfo(SymInfo);
  }
}

void Relocator::traceMergeStrings(const ELFSection *RelocationSection,
                                  const Relocation *R,
                                  const MergeableString *From,
                                  const MergeableString *To) const {
  ELFSection *OutputSection =
      From->Fragment->getOwningSection()->getOutputELFSection();
  std::string OutputSectionName =
      From->Fragment->getOwningSection()
          ->getOutputELFSection()
          ->getDecoratedName(getConfig().getOptions());
  if (!getConfig().getOptions().shouldTraceMergeStrSection(OutputSection))
    return;
  std::string SymName = R->getSymInfo()->getNameData();
  uint32_t Addend = R->getAddend();
  std::string Section =
      RelocationSection->getDecoratedName(getConfig().getOptions());
  std::string File =
      RelocationSection->getInputFile()->getInput()->decoratedPath();
  uint32_t OldOffset = From->InputOffset;
  std::string OldSection = From->Fragment->getOwningSection()->getDecoratedName(
      getConfig().getOptions());
  std::string OldFile = From->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();
  uint32_t NewOffset = To->InputOffset;
  std::string NewSection = To->Fragment->getOwningSection()->getDecoratedName(
      getConfig().getOptions());
  std::string NewFile = To->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();

  getConfig().raise(Diag::modifying_mergestr_reloc)
      << SymName << Addend << Section << File << OldOffset << OldSection
      << OldFile << NewOffset << NewSection << NewFile;
}

void Relocator::traceMergeConstants(const ELFSection *RelocationSection,
                                    const Relocation *R,
                                    const MergeableConstant *From,
                                    const MergeableConstant *To) const {
  std::string SymName = R->getSymInfo()->getNameData();
  uint32_t Addend = R->getAddend();
  std::string Section =
      RelocationSection->getDecoratedName(getConfig().getOptions());
  std::string File =
      RelocationSection->getInputFile()->getInput()->decoratedPath();
  uint32_t OldOffset = From->InputOffset;
  std::string OldSection = From->Fragment->getOwningSection()->getDecoratedName(
      getConfig().getOptions());
  std::string OldFile = From->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();
  uint32_t NewOffset = To->InputOffset;
  std::string NewSection = To->Fragment->getOwningSection()->getDecoratedName(
      getConfig().getOptions());
  std::string NewFile = To->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();

  getConfig().raise(Diag::modifying_mergeconst_reloc)
      << SymName << Addend << Section << File << OldOffset << OldSection
      << OldFile << NewOffset << NewSection << NewFile;
}

std::pair<Fragment *, uint64_t>
Relocator::findFragmentForMergeStr(const ELFSection *RelocationSection,
                                   const Relocation *R,
                                   MergeStringFragment *F) const {
  uint32_t Addend = getAddend(R);
  const MergeableString *String = F->findString(Addend);
  if (!String)
    return {nullptr, 0};

  uint32_t OffsetInString = Addend - String->InputOffset;

  OutputSectionEntry *OutputSection = F->getOwningSection()->getOutputSection();
  bool GlobalMerge = getConfig().getOptions().shouldGlobalStringMerge();
  if (const MergeableString *DeDuped =
          (!F->getOwningSection()->isAlloc() && GlobalMerge)
              ? getModule().getMergedNonAllocString(String)
              : OutputSection->getMergedString(String)) {
    if (getConfig().getPrinter()->isVerbose() ||
        getConfig().getPrinter()->traceMergeStrings())
      traceMergeStrings(RelocationSection, R, String, DeDuped);
    String = DeDuped;
  }

  return {String->Fragment, String->InputOffset + OffsetInString};
}

bool Relocator::doMergeStrings(ELFSection *S) {
  auto DoMergeStrReloc = [&](Relocation *R) -> void {
    if (!R->isMergeKind() || !R->getSymInfo()->isSection() ||
        getTarget().maySkipRelocProcessing(R))
      return;
    FragmentRef *OldTarget =
        R->targetFragRef() ? R->targetFragRef()
                           : R->getSymInfo()->getOutputSymbol()->getFragRef();
    auto *MSF = llvm::dyn_cast<MergeStringFragment>(OldTarget->getFragment());
    if (!MSF)
      return;
    auto [Frag, Offset] = findFragmentForMergeStr(S, R, MSF);
    if (!Frag)
      return;
    adjustAddend(R);
    /// Replace the target to point to the string directly.
    R->modifyRelocationFragmentRef(make<FragmentRef>(*Frag, Offset));
  };

  for (Relocation *R : S->getLink()->getRelocations())
    DoMergeStrReloc(R);
  return true;
}

bool Relocator::doMergeConstants(ELFSection *S) {
  auto DoMergeConstReloc = [&](Relocation *R) -> void {
    if (!R->isMergeKind() || !R->getSymInfo()->isSection() ||
        getTarget().maySkipRelocProcessing(R))
      return;
    FragmentRef *OldTarget =
        R->targetFragRef() ? R->targetFragRef()
                           : R->getSymInfo()->getOutputSymbol()->getFragRef();
    auto *MDF = llvm::dyn_cast<MergeDataFragment>(OldTarget->getFragment());
    if (!MDF)
      return;

    uint32_t Addend = getAddend(R);
    const MergeableConstant *C = MDF->getConstantAtOffset(Addend);
    if (!C)
      return;
    uint32_t OffsetInConstant = Addend - C->InputOffset;
    OutputSectionEntry *OutputSection =
        MDF->getOwningSection()->getOutputSection();
    if (const MergeableConstant *Merged = OutputSection->getMergedConstant(C)) {
      if (getConfig().getPrinter()->isVerbose() ||
          getConfig().getPrinter()->traceMergeConstants())
        traceMergeConstants(S, R, C, Merged);
      C = Merged;
    }

    // Recompute architecture-specific addend before replacing the fragment
    // target. Some targets encode/track addends differently (e.g. Hexagon).
    adjustAddend(R);
    // Point directly at the selected canonical constant while preserving the
    // original intra-constant byte offset.
    R->modifyRelocationFragmentRef(
        make<FragmentRef>(*C->Fragment, C->InputOffset + OffsetInConstant));
  };

  for (Relocation *R : S->getLink()->getRelocations())
    DoMergeConstReloc(R);
  return true;
}

std::string Relocator::getSymbolName(const ResolveInfo *R) const {
  return getModule().getNamePool().getDecoratedName(
      R, getConfig().getOptions().shouldDemangle());
}

std::string Relocator::getSectionName(const ELFSection *S) const {
  if (!S)
    return "";
  if (S->isRelocationKind())
    S = S->getLink();
  return S->getDecoratedName(getConfig().getOptions());
}

void Relocator::issueUndefRefForMagicSymbol(const Relocation &Reloc) {
  ResolveInfo *R = Reloc.getSymInfo();
  if (R && R->isUndef() && !R->isDyn() && !R->isWeak() && !R->isNull() &&
      getTarget().isSectionMagicSymbol(R->getName())) {
    issueUndefRef(Reloc, *R->getResolvedOrigin(), nullptr);
  }
}

void Relocator::issueInvisibleRef(Relocation &Reloc, InputFile &SourceInput) {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  if (getConfig().getOptions().getWarnOnce()) {
    uint64_t hash =
        llvm::hash_combine(std::string(Rsym->getNameData()), Invisible);
    auto sym = UndefHits.find(hash);
    if (sym != UndefHits.end() && sym->second == Invisible)
      return;
    UndefHits.insert(std::make_pair(hash, true));
  }

  llvm::StringRef link_type =
      getConfig().isSharedLibraryOrPIE() ? "a shared object" : "an executable";
  getConfig().raise(Diag::undef_sym_visibility)
      << SourceInput.getInput()->decoratedPath() << getName(Reloc.getType())
      << getSymbolName(Rsym) << Rsym->getVisibilityString() << link_type;
}

void Relocator::checkCrossReferences(Relocation &Reloc, InputFile &SourceInput,
                                     ELFSection &ReferredSection) {
  if (SourceInput.isInternal())
    return;
  auto no_cross_refs = getModule().getNonRefSections();

  OutputSectionEntry *SrcSect = ReferredSection.getOutputSection();
  if (!SrcSect)
    return;
  auto src_in_list = no_cross_refs.find(SrcSect->getName().str());
  if (src_in_list == no_cross_refs.end())
    return;

  LDSymbol *OutSym = Reloc.getSymInfo()->getOutputSymbol();
  ELFSection *TargetSect = nullptr;
  if (OutSym)
    TargetSect = Reloc.outputSection();
  if (!TargetSect)
    return;
  auto target_in_list = no_cross_refs.find(TargetSect->getName().str());
  if (target_in_list == no_cross_refs.end() ||
      target_in_list->second != src_in_list->second)
    return;

  std::lock_guard<std::mutex> RelocGuard(RelocationMutex);

  std::stringstream Ss;
  Ss << "0x" << std::hex << Reloc.getTargetRef()->getOffset();
  std::string CallerSymPosHex(Ss.str());

  std::string CallerFileName = SourceInput.getInput()->decoratedPath();
  InputFile *defined_file = OutSym->getResolveInfo()->getResolvedOrigin();
  std::string callee_file_name = defined_file->getInput()->decoratedPath();
  getConfig().raise(Diag::prohibited_cross_ref)
      << getSymbolName(Reloc.getSymInfo()) << CallerFileName
      << getSectionName(&ReferredSection) << CallerSymPosHex
      << getSectionName(SrcSect->getSection()) << getSectionName(TargetSect)
      << callee_file_name;
  if (!getConfig().getDiagEngine()->diagnose())
    getModule().setFailure(true);
}

void Relocator::issueUndefRef(const Relocation &Reloc, InputFile &SourceInput,
                              ELFSection *Section) {

  std::string RelocSym(Reloc.getSymInfo()->getNameData());
  FragmentRef::Offset UndefSymPos = Reloc.getTargetRef()->getOffset();

  if (getConfig().getOptions().getWarnOnce()) {
    uint64_t hash = llvm::hash_combine(RelocSym, Undef);
    auto sym = UndefHits.find(hash);
    if (sym != UndefHits.end() && sym->second == true)
      return;
    UndefHits.insert(std::make_pair(hash, true));
  }

  if (!getConfig().getDiagEngine()->diagnose())
    getModule().setFailure(true);

  std::stringstream Ss;
  Ss << "0x" << std::hex << UndefSymPos;
  std::string undef_sym_pos_hex(Ss.str());

  ResolveInfo *CallerFile = nullptr;
  ResolveInfo *caller_func = nullptr;

  if (Reloc.getSymInfo()->getType() == ResolveInfo::Function) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<eld::ELFObjectFile>(&SourceInput);
    for (auto &sym : ObjFile->getSymbols()) {
      if (sym->getResolveInfo()->isFile())
        CallerFile = sym->getResolveInfo();

      if (sym->getResolveInfo()->isFunc() && sym->getValue() <= UndefSymPos &&
          sym->getValue() + sym->getSize() > UndefSymPos)
        caller_func = sym->getResolveInfo();

      if (CallerFile && caller_func)
        break;
    }
  }

  if (!CallerFile || !caller_func) {
    getConfig().raise(Diag::undefined_reference)
        << getSymbolName(Reloc.getSymInfo())
        << SourceInput.getInput()->decoratedPath() << getSectionName(Section)
        << undef_sym_pos_hex;
    return;
  }

  getConfig().raise(Diag::undefined_reference_text)
      << getSymbolName(Reloc.getSymInfo())
      << SourceInput.getInput()->decoratedPath() << getSymbolName(CallerFile)
      << getSymbolName(caller_func);
}

uint32_t Relocator::getRelocType(std::string RelocName) {
  if (!RelocNameMap.size()) {
    for (uint32_t I = 0; I < getNumRelocs(); ++I) {
      std::string Name = getName(I);
      if (Name.empty())
        continue;
      RelocNameMap[Name] = I;
    }
  }
  if (RelocNameMap.find(RelocName) == RelocNameMap.end())
    return UINT32_MAX;
  return RelocNameMap[RelocName];
}

bool Relocator::reportNonPICRelocation(const Relocation &Reloc) const {
  const auto *sym = Reloc.getSymInfo();
  getConfig().raise(Diag::non_pic_relocation)
      << getName(Reloc.getType()) << sym->getNameData()
      << Reloc.getSourcePath(getConfig().getOptions());
  return false;
}

bool Relocator::checkPICRelocSupported(const Relocation &Reloc) const {
  if (!getConfig().isSharedLibraryOrPIE())
    return true;
  if (isPICRelocTypeSupported(Reloc))
    return true;
  return reportNonPICRelocation(Reloc);
}

bool Relocator::checkDynamicRelocAllowed(const Relocation &Reloc,
                                         const ELFSection &Section,
                                         bool IsAbs) const {
  if (!getConfig().isSharedLibraryOrPIE())
    return true;

  // -z text (default) rejects dynamic relocations in read-only output sections.
  if (Section.isAlloc() && getTarget().isTargetReadOnly(Section) &&
      !getConfig().getOptions().getTextRelocsAllowed())
    return reportNonPICRelocation(Reloc);

  // Truncated absolute relocations cannot be safely represented as dynamic
  // relocations for 64-bit outputs.
  if (IsAbs && getConfig().getTargetOptions().is64Bits() &&
      getSize(Reloc.getType()) < 64)
    return reportNonPICRelocation(Reloc);

  if (!isDynamicRelocSupported(Reloc))
    return reportNonPICRelocation(Reloc);
  return true;
}

bool Relocator::doDeMangle() const {
  return getConfig().getOptions().shouldDemangle();
}

Relocation::Address Relocator::getSymValue(const Relocation *R) {
  if (R->getSymInfo() && R->getSymInfo()->isThreadLocal())
    return getTarget().finalizeTLSSymbol(R->getSymInfo()->getOutputSymbol());
  return R->symValue(getModule(), getConfig());
}

std::optional<uint64_t> Relocator::getFirstTLSSegmentVirtualAddr() const {
  const auto &ELFSegTable = getTarget().getELFSegmentTable();
  const auto &TLSSegments = ELFSegTable.getSegments(llvm::ELF::PT_TLS);
  if (TLSSegments.empty())
    return std::nullopt;
  return TLSSegments[0]->getVaddr();
}

std::optional<uint64_t> Relocator::getMaxTLSSegmentAlign() const {
  const auto &ELFSegTable = getTarget().getELFSegmentTable();
  const auto &TLSSegments = ELFSegTable.getSegments(llvm::ELF::PT_TLS);
  if (TLSSegments.empty())
    return std::nullopt;
  uint64_t TLSAlign = 0;
  for (const auto &S : TLSSegments)
    TLSAlign = std::max(TLSAlign, S->getAlign());
  return TLSAlign;
}

Relocator::Result eld::checkSignedRange(Relocation &Rel, Relocator &R,
                                        int64_t Value, unsigned int Bits) {

  if (Value == llvm::SignExtend64(Value, Bits))
    return Relocator::OK;

  Rel.issueSignedOverflow(R, R.getConfig(), Value, llvm::minIntN(Bits),
                          llvm::maxIntN(Bits));
  return Relocator::Overflow;
}

Relocator::Result eld::reportUnsignedOverflow(Relocation &Rel, Relocator &R,
                                              uint64_t Value,
                                              unsigned int Bits) {

  if (Bits == 64 || Value >> Bits == 0)
    return Relocator::OK;

  Rel.issueUnsignedOverflow(R, R.getConfig(), Value, 0, llvm::maxUIntN(Bits));
  return Relocator::Overflow;
}
