//===- Relocator.cpp-------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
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
  const auto &Inputs = m_Module.getObjectList();
  DeferredRelocations.clear();
  DeferredRelocations.resize(Inputs.size());
  for (size_t I = 0; I != Inputs.size(); ++I) {
    const auto *ObjFile = llvm::dyn_cast<ELFObjectFile>(Inputs[I]);
    if (!ObjFile)
      continue;
    auto &Sections = DeferredRelocations[I].Sections;
    Sections.reserve(ObjFile->getRelocationSections().size());
    for (ELFSection *Rs : ObjFile->getRelocationSections())
      Sections.push_back({Rs->getLink(), {}, {}});
  }
}

void Relocator::diagnoseUnsupportedReloc(const Relocation &Reloc,
                                         const ELFSection &Section,
                                         const InputFile &Input) const {
  config().raise(Diag::unsupported_reloc)
      << Reloc.type() << Section.getDecoratedName(config().options())
      << Input.getInput()->decoratedPath();
  m_Module.setFailure(true);
}

bool Relocator::canIssueUndefRef(ResolveInfo *Sym) {
  return getTarget().canIssueUndef(Sym);
}

bool Relocator::scanRelocationPrologue(Relocation &Reloc, ELFSection &Section,
                                       InputFile &Input) {
  if (LinkerConfig::Object == config().codeGenType())
    return false;

  // TODO: phase 1 runs concurrently, so the order in which these diagnostics
  // interleave between input files is not deterministic.
  if (!isRelocSupported(Reloc)) {
    diagnoseUnsupportedReloc(Reloc, Section, Input);
    return false;
  }

  if (!checkPICRelocSupported(Reloc))
    return false;

  ResolveInfo *Sym = Reloc.symInfo();
  assert(nullptr != Sym &&
         "ResolveInfo of relocation not set while scanRelocation");

  if (m_Module.getPrinter()->traceReloc()) {
    std::string RelocName = getName(Reloc.type());
    if (config().options().traceReloc(RelocName))
      config().raise(Diag::reloc_trace)
          << RelocName << Sym->name() << Input.getInput()->decoratedPath();
  }

  // Report an undefined reference for the relocation target symbol.
  if ((Sym->isUndef() || Sym->isBitCode()) && canIssueUndefRef(Sym)) {
    std::lock_guard<std::mutex> relocGuard(m_RelocMutex);
    if (Sym->visibility() != ResolveInfo::Default)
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
  const ScanAction scanAction = getScanAction(Reloc, *LinkedSection);
  if (scanAction == ScanAction::None)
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

  if (scanAction == ScanAction::GOT || scanAction == ScanAction::PLT) {
    const uint32_t SymbolFlags =
        scanAction == ScanAction::GOT ? ReserveGOT : ReservePLT;
    uint32_t &SeenFlags =
        DeferredRelocations[InputIndex].SymbolScanFlags[Reloc.symInfo()];
    const uint32_t NewFlags = SymbolFlags & ~SeenFlags;
    SeenFlags |= SymbolFlags;
    if (NewFlags != None)
      Deferred.SymbolScans.push_back({RelocIndex, &Reloc, NewFlags});
    return;
  }

  if (!Deferred.Ranges.empty() && Deferred.Ranges.back().End == RelocIndex) {
    ++Deferred.Ranges.back().End;
  } else {
    Deferred.Ranges.push_back({RelocIndex, RelocIndex + 1});
  }
}

void Relocator::scanDeferredRelocations(CopyRelocs &CopyRelocSet) {
  const auto &Inputs = m_Module.getObjectList();
  for (size_t I = 0; I != Inputs.size(); ++I) {
    for (const DeferredSection &Deferred : DeferredRelocations[I].Sections) {
      if (Deferred.Ranges.empty() && Deferred.SymbolScans.empty())
        continue;
      auto Relocations = Deferred.Section->getRelocations();

      auto scanSymbol = [&](const DeferredSymbolScan &SymbolScan) {
        ResolveInfo *Sym = SymbolScan.Reloc->symInfo();
        ASSERT(SymbolScan.Flags == ReserveGOT || SymbolScan.Flags == ReservePLT,
               "per-symbol relocation scan must request one slot kind");
        if (Sym->reserved() & SymbolScan.Flags)
          return;
        scanDeferredRelocation(*Inputs[I], *SymbolScan.Reloc, *Deferred.Section,
                               CopyRelocSet);
        assert((Sym->reserved() & SymbolScan.Flags) &&
               "per-symbol scan did not reserve the requested slot");
      };

      size_t SymbolScanIndex = 0;
      for (const DeferredRange &Range : Deferred.Ranges) {
        while (SymbolScanIndex != Deferred.SymbolScans.size() &&
               Deferred.SymbolScans[SymbolScanIndex].RelocationIndex <
                   Range.Begin)
          scanSymbol(Deferred.SymbolScans[SymbolScanIndex++]);
        ASSERT(Range.End <= Deferred.Section->getRelocationCount(),
               "deferred relocation range exceeds section size");
        for (size_t J = Range.Begin; J != Range.End; ++J) {
          ASSERT(SymbolScanIndex == Deferred.SymbolScans.size() ||
                     Deferred.SymbolScans[SymbolScanIndex].RelocationIndex != J,
                 "per-symbol scan also recorded as a deferred relocation");
          scanDeferredRelocation(*Inputs[I], **(Relocations.begin() + J),
                                 *Deferred.Section, CopyRelocSet);
        }
      }
      while (SymbolScanIndex != Deferred.SymbolScans.size())
        scanSymbol(Deferred.SymbolScans[SymbolScanIndex++]);
    }
  }
  DeferredRelocations.clear();
}

//===----------------------------------------------------------------------===//
// Relocator
//===----------------------------------------------------------------------===//
void Relocator::partialScanRelocation(Relocation &pReloc,
                                      const ELFSection &pSection) {
  // if we meet a section symbol
  if (pReloc.symInfo()->type() == ResolveInfo::Section) {
    LDSymbol *input_sym = pReloc.symInfo()->outSymbol();

    // 1. update the relocation target offset
    assert(input_sym->hasFragRef());
    uint64_t offset = input_sym->fragRef()->getOutputOffset(m_Module);
    pReloc.target() += offset;

    // 2. get output section symbol
    // get the output ELFSection which the symbol defined in
    ELFSection *out_sect = input_sym->fragRef()->getOutputELFSection();
    ResolveInfo *sym_info = m_Module.getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    pReloc.setSymInfo(sym_info);
  }
}

void Relocator::traceMergeStrings(const ELFSection *RelocationSection,
                                  const Relocation *R,
                                  const MergeableString *From,
                                  const MergeableString *To) const {
  ELFSection *OutputSection =
      From->Fragment->getOwningSection()->getOutputELFSection();
  std::string OutputSectionName = From->Fragment->getOwningSection()
                                      ->getOutputELFSection()
                                      ->getDecoratedName(m_Config.options());
  if (!m_Config.options().shouldTraceMergeStrSection(OutputSection))
    return;
  std::string SymName = R->symInfo()->name();
  uint32_t Addend = R->addend();
  std::string Section = RelocationSection->getDecoratedName(m_Config.options());
  std::string File =
      RelocationSection->getInputFile()->getInput()->decoratedPath();
  uint32_t OldOffset = From->InputOffset;
  std::string OldSection =
      From->Fragment->getOwningSection()->getDecoratedName(m_Config.options());
  std::string OldFile = From->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();
  uint32_t NewOffset = To->InputOffset;
  std::string NewSection =
      To->Fragment->getOwningSection()->getDecoratedName(m_Config.options());
  std::string NewFile = To->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();

  m_Config.raise(Diag::modifying_mergestr_reloc)
      << SymName << Addend << Section << File << OldOffset << OldSection
      << OldFile << NewOffset << NewSection << NewFile;
}

void Relocator::traceMergeConstants(const ELFSection *RelocationSection,
                                    const Relocation *R,
                                    const MergeableConstant *From,
                                    const MergeableConstant *To) const {
  std::string SymName = R->symInfo()->name();
  uint32_t Addend = R->addend();
  std::string Section = RelocationSection->getDecoratedName(m_Config.options());
  std::string File =
      RelocationSection->getInputFile()->getInput()->decoratedPath();
  uint32_t OldOffset = From->InputOffset;
  std::string OldSection =
      From->Fragment->getOwningSection()->getDecoratedName(m_Config.options());
  std::string OldFile = From->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();
  uint32_t NewOffset = To->InputOffset;
  std::string NewSection =
      To->Fragment->getOwningSection()->getDecoratedName(m_Config.options());
  std::string NewFile = To->Fragment->getOwningSection()
                            ->getInputFile()
                            ->getInput()
                            ->decoratedPath();

  m_Config.raise(Diag::modifying_mergeconst_reloc)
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
  bool GlobalMerge = m_Config.options().shouldGlobalStringMerge();
  if (const MergeableString *DeDuped =
          (!F->getOwningSection()->isAlloc() && GlobalMerge)
              ? m_Module.getMergedNonAllocString(String)
              : OutputSection->getMergedString(String)) {
    if (m_Config.getPrinter()->isVerbose() ||
        m_Config.getPrinter()->traceMergeStrings())
      traceMergeStrings(RelocationSection, R, String, DeDuped);
    String = DeDuped;
  }

  return {String->Fragment, String->InputOffset + OffsetInString};
}

bool Relocator::doMergeStrings(ELFSection *S) {
  auto DoMergeStrReloc = [&](Relocation *R) -> void {
    if (!R->isMergeKind() || !R->symInfo()->isSection() ||
        getTarget().maySkipRelocProcessing(R))
      return;
    FragmentRef *OldTarget = R->targetFragRef()
                                 ? R->targetFragRef()
                                 : R->symInfo()->outSymbol()->fragRef();
    auto *MSF = llvm::dyn_cast<MergeStringFragment>(OldTarget->frag());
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
    if (!R->isMergeKind() || !R->symInfo()->isSection() ||
        getTarget().maySkipRelocProcessing(R))
      return;
    FragmentRef *OldTarget = R->targetFragRef()
                                 ? R->targetFragRef()
                                 : R->symInfo()->outSymbol()->fragRef();
    auto *MDF = llvm::dyn_cast<MergeDataFragment>(OldTarget->frag());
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
      if (m_Config.getPrinter()->isVerbose() ||
          m_Config.getPrinter()->traceMergeConstants())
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
  return m_Module.getNamePool().getDecoratedName(
      R, m_Config.options().shouldDemangle());
}

std::string Relocator::getSectionName(const ELFSection *S) const {
  if (!S)
    return "";
  if (S->isRelocationKind())
    S = S->getLink();
  return S->getDecoratedName(m_Config.options());
}

void Relocator::issueUndefRefForMagicSymbol(const Relocation &Reloc) {
  ResolveInfo *R = Reloc.symInfo();
  if (R && R->isUndef() && !R->isDyn() && !R->isWeak() && !R->isNull() &&
      getTarget().isSectionMagicSymbol(R->getName())) {
    issueUndefRef(Reloc, *R->resolvedOrigin(), nullptr);
  }
}

void Relocator::issueInvisibleRef(Relocation &pReloc, InputFile &pInput) {
  ResolveInfo *rsym = pReloc.symInfo();
  if (m_Config.options().warnOnce()) {
    uint64_t hash = llvm::hash_combine(std::string(rsym->name()), Invisible);
    auto sym = UndefHits.find(hash);
    if (sym != UndefHits.end() && sym->second == Invisible)
      return;
    UndefHits.insert(std::make_pair(hash, true));
  }

  llvm::StringRef link_type = m_Config.codeGenType() == LinkerConfig::DynObj
                                  ? "a shared object"
                                  : "an executable";
  config().raise(Diag::undef_sym_visibility)
      << pInput.getInput()->decoratedPath() << getName(pReloc.type())
      << getSymbolName(rsym) << rsym->getVisibilityString() << link_type;
}

void Relocator::checkCrossReferences(Relocation &pReloc, InputFile &pInput,
                                     ELFSection &pReferredSect) {
  if (pInput.isInternal())
    return;
  auto no_cross_refs = m_Module.getNonRefSections();

  OutputSectionEntry *src_sect = pReferredSect.getOutputSection();
  if (!src_sect)
    return;
  auto src_in_list = no_cross_refs.find(src_sect->name().str());
  if (src_in_list == no_cross_refs.end())
    return;

  LDSymbol *outSym = pReloc.symInfo()->outSymbol();
  ELFSection *target_sect = nullptr;
  if (outSym)
    target_sect = pReloc.outputSection();
  if (!target_sect)
    return;
  auto target_in_list = no_cross_refs.find(target_sect->name().str());
  if (target_in_list == no_cross_refs.end() ||
      target_in_list->second != src_in_list->second)
    return;

  std::lock_guard<std::mutex> relocGuard(m_RelocMutex);

  std::stringstream ss;
  ss << "0x" << std::hex << pReloc.targetRef()->offset();
  std::string caller_sym_pos_hex(ss.str());

  std::string caller_file_name = pInput.getInput()->decoratedPath();
  InputFile *defined_file = outSym->resolveInfo()->resolvedOrigin();
  std::string callee_file_name = defined_file->getInput()->decoratedPath();
  config().raise(Diag::prohibited_cross_ref)
      << getSymbolName(pReloc.symInfo()) << caller_file_name
      << getSectionName(&pReferredSect) << caller_sym_pos_hex
      << getSectionName(src_sect->getSection()) << getSectionName(target_sect)
      << callee_file_name;
  if (!config().getDiagEngine()->diagnose())
    m_Module.setFailure(true);
}

void Relocator::issueUndefRef(const Relocation &pReloc, InputFile &pInput,
                              ELFSection *pSection) {

  std::string reloc_sym(pReloc.symInfo()->name());
  FragmentRef::Offset undef_sym_pos = pReloc.targetRef()->offset();

  if (m_Config.options().warnOnce()) {
    uint64_t hash = llvm::hash_combine(reloc_sym, Undef);
    auto sym = UndefHits.find(hash);
    if (sym != UndefHits.end() && sym->second == true)
      return;
    UndefHits.insert(std::make_pair(hash, true));
  }

  if (!config().getDiagEngine()->diagnose())
    m_Module.setFailure(true);

  std::stringstream ss;
  ss << "0x" << std::hex << undef_sym_pos;
  std::string undef_sym_pos_hex(ss.str());

  ResolveInfo *caller_file = nullptr;
  ResolveInfo *caller_func = nullptr;

  if (pReloc.symInfo()->type() == ResolveInfo::Function) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<eld::ELFObjectFile>(&pInput);
    for (auto &sym : ObjFile->getSymbols()) {
      if (sym->resolveInfo()->isFile())
        caller_file = sym->resolveInfo();

      if (sym->resolveInfo()->isFunc() && sym->value() <= undef_sym_pos &&
          sym->value() + sym->size() > undef_sym_pos)
        caller_func = sym->resolveInfo();

      if (caller_file && caller_func)
        break;
    }
  }

  if (!caller_file || !caller_func) {
    config().raise(Diag::undefined_reference)
        << getSymbolName(pReloc.symInfo()) << pInput.getInput()->decoratedPath()
        << getSectionName(pSection) << undef_sym_pos_hex;
    return;
  }

  config().raise(Diag::undefined_reference_text)
      << getSymbolName(pReloc.symInfo()) << pInput.getInput()->decoratedPath()
      << getSymbolName(caller_file) << getSymbolName(caller_func);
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

bool Relocator::reportNonPICRelocation(const Relocation &reloc) const {
  const auto *sym = reloc.symInfo();
  config().raise(Diag::non_pic_relocation)
      << getName(reloc.type()) << sym->name()
      << reloc.getSourcePath(config().options());
  return false;
}

bool Relocator::checkPICRelocSupported(const Relocation &reloc) const {
  if (!config().isCodeIndep())
    return true;
  if (isPICRelocTypeSupported(reloc))
    return true;
  return reportNonPICRelocation(reloc);
}

bool Relocator::checkDynamicRelocAllowed(const Relocation &reloc,
                                         const ELFSection &section,
                                         bool isAbs) const {
  if (!config().isCodeIndep())
    return true;

  // -z text (default) rejects dynamic relocations in read-only output sections.
  if (section.isAlloc() && getTarget().isTargetReadOnly(section) &&
      !config().options().textRelocsAllowed())
    return reportNonPICRelocation(reloc);

  // Truncated absolute relocations cannot be safely represented as dynamic
  // relocations for 64-bit outputs.
  if (isAbs && config().targets().is64Bits() && getSize(reloc.type()) < 64)
    return reportNonPICRelocation(reloc);

  if (!isDynamicRelocSupported(reloc))
    return reportNonPICRelocation(reloc);
  return true;
}

bool Relocator::doDeMangle() const {
  return m_Config.options().shouldDemangle();
}

Relocation::Address Relocator::getSymValue(const Relocation *R) {
  if (R->symInfo() && R->symInfo()->isThreadLocal())
    return getTarget().finalizeTLSSymbol(R->symInfo()->outSymbol());
  return R->symValue(m_Module);
}

std::optional<uint64_t> Relocator::getFirstTLSSegmentVirtualAddr() const {
  const auto &ELFSegTable = getTarget().elfSegmentTable();
  const auto &TLSSegments = ELFSegTable.getSegments(llvm::ELF::PT_TLS);
  if (TLSSegments.empty())
    return std::nullopt;
  return TLSSegments[0]->vaddr();
}

std::optional<uint64_t> Relocator::getMaxTLSSegmentAlign() const {
  const auto &ELFSegTable = getTarget().elfSegmentTable();
  const auto &TLSSegments = ELFSegTable.getSegments(llvm::ELF::PT_TLS);
  if (TLSSegments.empty())
    return std::nullopt;
  uint64_t TLSAlign = 0;
  for (const auto &S : TLSSegments)
    TLSAlign = std::max(TLSAlign, S->align());
  return TLSAlign;
}

Relocator::Result eld::checkSignedRange(Relocation &Rel, Relocator &R,
                                        int64_t Value, unsigned int Bits) {

  if (Value == llvm::SignExtend64(Value, Bits))
    return Relocator::OK;

  Rel.issueSignedOverflow(R, Value, llvm::minIntN(Bits), llvm::maxIntN(Bits));
  return Relocator::Overflow;
}

Relocator::Result eld::reportUnsignedOverflow(Relocation &Rel, Relocator &R,
                                              uint64_t Value,
                                              unsigned int Bits) {

  if (Bits == 64 || Value >> Bits == 0)
    return Relocator::OK;

  Rel.issueUnsignedOverflow(R, Value, 0, llvm::maxUIntN(Bits));
  return Relocator::Overflow;
}
