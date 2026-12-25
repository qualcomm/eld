//===- ARMLDBackend.cpp----------------------------------------------------===//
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
#include "ARMLDBackend.h"
#include "ARM.h"
#include "ARMAttributeFragment.h"
#include "ARMEXIDXFragment.h"
#include "ARMInfo.h"
#include "ARMRelocator.h"
#include "ARMToARMStub.h"
#include "ARMToTHMStub.h"
#include "THMToARMStub.h"
#include "THMToTHMStub.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/BranchIsland/StubFactory.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MemoryRegion.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/ARMEHABI.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/Program.h"
#include <algorithm>
#include <cstring>
#include <limits>

using namespace eld;
using namespace llvm;

// References to .ARM.extab sections have bit 31 clear and are not the
// special EXIDX_CANTUNWIND entry.
static bool isExtabRef(uint32_t unwind) {
  return (unwind & 0x80000000u) == 0 && unwind != ARM::EHABI::EXIDX_CANTUNWIND;
}

//===----------------------------------------------------------------------===//
// ARMGNULDBackend
//===----------------------------------------------------------------------===//
ARMGNULDBackend::ARMGNULDBackend(LinkerConfig &Config, eld::Module &LinkModule,
                                 TargetInfo *Info)
    : GNULDBackend(Config, LinkModule, Info) {}

ARMGNULDBackend::~ARMGNULDBackend() = default;

bool ARMGNULDBackend::initBRIslandFactory() {
  if (!getBRIslandFactory()) {
    IslandFactory = make<BranchIslandFactory>(false, getConfig());
  }
  return true;
}

bool ARMGNULDBackend::initStubFactory() {
  if (!getStubFactory())
    StubFactoryInstance = make<StubFactory>();
  return true;
}

void ARMGNULDBackend::createAttributeSection(uint32_t Flag, uint32_t Align) {
  if (getARMAttributeSection())
    return;
  setARMAttributeSection(getModule().createInternalSection(
      Module::InternalInputType::Attributes, LinkerSectionKind::Internal,
      ".ARM.attributes", llvm::ELF::SHT_ARM_ATTRIBUTES, Flag, Align));
}

void ARMGNULDBackend::initDynamicSections(InputFile &InputFile) {
  GNULDBackend::initDynamicSections(InputFile,
                                    {llvm::ELF::SHT_REL, 4, 4, 4, 4});
}

void ARMGNULDBackend::initTargetSections(ObjectBuilder &Builder) {
  // Create an .ARM.attribute section, if not already created
  createAttributeSection(0, 1);

  // FIXME: Currently we set exidx and extab to "Exception" and directly emit
  // them from input
  setEXIDXSection(getModule().createInternalSection(
      Module::InternalInputType::Exception, LinkerSectionKind::Internal,
      ".ARM.exidx", llvm::ELF::SHT_ARM_EXIDX,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_LINK_ORDER, 4));

  // For final links (executables and shared libraries), create a separate
  // internal sentinel section that holds the 8-byte CANTUNWIND terminator.
  // Its section type and name match *(.ARM.exidx*) linker script rules so it
  // is always placed last.  Partial links (-r) do not get a sentinel.
  if (!getConfig().isLinkPartial()) {
    EXIDXSentinelSection = getModule().createInternalSection(
        Module::InternalInputType::Exception, LinkerSectionKind::Internal,
        ".ARM.exidx", llvm::ELF::SHT_ARM_EXIDX,
        llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_LINK_ORDER, 4);
    SentinelFrag = make<EXIDXSentinelFragment>(EXIDXSentinelSection);
    EXIDXSentinelSection->addFragment(SentinelFrag);
    LayoutInfo *LI = getModule().getLayoutInfo();
    if (LI)
      LI->recordFragment(EXIDXSentinelSection->getInputFile(),
                         EXIDXSentinelSection, SentinelFrag);
  }
}

void ARMGNULDBackend::initTargetSymbols() {
  // Define the symbol _GLOBAL_OFFSET_TABLE_ if there is a symbol with the
  // same name in input
  auto SymbolName = "_GLOBAL_OFFSET_TABLE_";
  if (!getConfig().isLinkPartial()) {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Hidden);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    if (LDSymbol *GOTSymbol = getGOTSymbol())
      GOTSymbol->setShouldIgnore(false);
  }

  // If linker script, lets not add this symbol.
  if (getModule().getScript().getLinkerScriptHasSectionsCommand())
    return;

  const NamePool &NP = getModule().getNamePool();
  SymbolName = "__exidx_start";
  const ResolveInfo *EXIDXStartInfo = NP.findInfo(SymbolName);
  if (EXIDXStartInfo && EXIDXStartInfo->isUndef()) {
    EXIDXStartSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Unresolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Global,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Visibility::Hidden);
    if (EXIDXStartSymbol) {
      EXIDXStartSymbol->setShouldIgnore(false);
      if (getConfig().getOptions().isSymbolTracingRequested() &&
          getConfig().getOptions().traceSymbol(SymbolName))
        getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    }
  }
  SymbolName = "__exidx_end";
  const ResolveInfo *EXIDXEndInfo = NP.findInfo(SymbolName);
  if (EXIDXEndInfo && EXIDXEndInfo->isUndef()) {
    EXIDXEndSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Unresolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Global,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Visibility::Hidden);

    if (EXIDXEndSymbol) {
      EXIDXEndSymbol->setShouldIgnore(false);
      if (getConfig().getOptions().isSymbolTracingRequested() &&
          getConfig().getOptions().traceSymbol(SymbolName))
        getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    }
  }
  SymbolName = "__RWPI_BASE__";
  RWPIBaseSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null());
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  if (RWPIBaseSymbol)
    RWPIBaseSymbol->setShouldIgnore(false);
}

bool ARMGNULDBackend::initRelocator() {
  if (nullptr == TargetRelocator) {
    TargetRelocator = make<ARMRelocator>(*this, getConfig(), getModule());
  }
  return true;
}

Relocator *ARMGNULDBackend::getRelocator() const {
  assert(nullptr != TargetRelocator);
  return TargetRelocator;
}

void ARMGNULDBackend::doPreLayout() {
  if (isMicroController() && (getConfig().isSharedLibraryOrPIE() ||
                              (getConfig().getOptions().isPIE()))) {
    getConfig().raise(Diag::not_supported) << "SharedLibrary/PIE"
                                           << "Cortex-M";
    getModule().setFailure(true);
    return;
  }

  // set .got size
  // when building shared object, the .got section is must
  if (!getConfig().isLinkPartial()) {
    getRelaPLT()->setSize(getRelaPLT()->getRelocationCount() *
                          getRelEntrySize());
    getRelaDyn()->setSize(getRelaDyn()->getRelocationCount() *
                          getRelEntrySize());
    getModule().addOutputSection(getRelaPLT());
    getModule().addOutputSection(getRelaDyn());
  }

  // For each EXIDX input section, ensure its output section's sh_link points
  // to the output .text section (not the raw input section).  This is needed
  // because ObjectBuilder stores the input-section link on the output section;
  // getSectLink must return an output section index. Final links select the
  // link for a merged .ARM.exidx section after sorting below.
  for (const auto &KV : EXIDXFragments) {
    EXIDXFragment *Frag = KV.second;
    ELFSection *InputExidx = Frag->getOwningSection();
    if (!InputExidx)
      continue;
    ELFSection *OutExidx = InputExidx->getOutputELFSection();
    if (!OutExidx || OutExidx->isIgnore() || OutExidx->isDiscard())
      continue;
    ELFSection *InputLink = InputExidx->getLink();
    if (!InputLink)
      continue;
    ELFSection *OutLink = InputLink->getOutputELFSection();
    if (OutLink)
      OutExidx->setLink(OutLink);
  }
}

bool ARMGNULDBackend::sortEXIDX() {
  // ARM EHABI requires .ARM.exidx entries to be sorted by the address of
  // the function each entry describes.
  ELFSection *E =
      getModule().getScript().getSectionMap().find(llvm::ELF::SHT_ARM_EXIDX);

  if (!E)
    return false;

  OutputSectionEntry *O = E->getOutputSection();
  if (!O)
    return false;

  const uint64_t OriginalSize = O->getSection()->getSize();

  const uint64_t MaxSortKey = std::numeric_limits<uint64_t>::max();

  // Fast membership test: set of all EXIDXFragment pointers produced by
  // readSection(). Used to distinguish EXIDX fragments from other fragments
  // (e.g. non-EXIDX fragments that may share the same output section rule).
  llvm::DenseSet<Fragment *> EXIDXFragSet;
  EXIDXFragSet.reserve(EXIDXFragments.size());
  for (const auto &KV : EXIDXFragments)
    EXIDXFragSet.insert(KV.second);

  DiagnosticEngine *Diag = getConfig().getDiagEngine();

  // Setup RuleKeys for linker script rule container sorting
  llvm::DenseMap<RuleContainer *, uint64_t> RuleKey;
  for (auto &In : *O)
    RuleKey[In] = MaxSortKey;

  for (auto &In : *O) {
    ELFSection *S = In->getSection();
    if (!S)
      continue;

    // Sort key for each fragment in this rule's section: the lowest function
    // address covered by that fragment. Non-EXIDX fragments are not inserted
    // here and retain their relative order via OriginalFragOffsets.
    llvm::DenseMap<Fragment *, uint64_t> FragSortKeys;

    // Pre-sort layout offsets of every fragment in this rule's section.
    // Used as a stable tiebreaker so fragments with equal keys (or non-EXIDX
    // fragments) keep their original relative order after stable_sort.
    llvm::DenseMap<Fragment *, uint32_t> OriginalFragOffsets;
    bool SawEXIDXFrag = false;
    for (Fragment *F : S->getFragmentList())
      OriginalFragOffsets[F] = F->getOffset(Diag);

    for (Fragment *F : S->getFragmentList()) {
      if (!EXIDXFragSet.contains(F))
        continue;
      SawEXIDXFrag = true;
      FragSortKeys[F] = MaxSortKey;

      EXIDXFragment *EXIDX = dyn_cast<EXIDXFragment>(F);
      if (!EXIDX)
        continue;
      ELFSection *Owning = EXIDX->getOwningSection();
      if (!Owning)
        continue;
      auto &Pieces = EXIDX->getPieces();
      if (Pieces.empty())
        continue;

      // Sort key for each 8-byte EXIDX piece (entry) within this fragment,
      // keyed by the piece's input section offset. Initialised to MaxSortKey
      // and then narrowed to the lowest function address found via relocations.
      llvm::DenseMap<uint32_t, uint64_t> SortKeys;

      // Original index of each piece (by input offset) before sorting.
      // Used as a tiebreaker so pieces with identical function addresses
      // retain their original order, preserving stable sort semantics.
      llvm::DenseMap<uint32_t, uint32_t> OriginalOrder;
      for (uint32_t I = 0, N = Pieces.size(); I != N; ++I) {
        const uint32_t InputOffset = Pieces[I].InputOffset;
        SortKeys[InputOffset] = MaxSortKey;
        OriginalOrder[InputOffset] = I;
      }

      // The first word of an EXIDX entry anchors the described function.
      for (Relocation *R : Owning->getRelocations()) {
        if (!R || !R->getTargetRef() || R->getTargetRef()->isNull())
          continue;
        if (R->getTargetRef()->getFragment() != EXIDX)
          continue;
        // R_ARM_NONE (type 0) is a personality-function hint with no address
        // contribution; skip it to avoid using the personality routine address
        // as a sort key.
        if (R->getType() == llvm::ELF::R_ARM_NONE)
          continue;

        const uint32_t RelocOffset = EXIDX->getRelocationInputOffset(R);
        EXIDXPiece Piece = EXIDX->getPiece(RelocOffset);
        if (RelocOffset != Piece.InputOffset)
          continue;

        int64_t Candidate =
            static_cast<int64_t>(R->symValue(getModule(), getConfig())) +
            static_cast<int64_t>(R->getAddend());
        uint64_t &Key = SortKeys[Piece.InputOffset];
        Key = std::min(Key, static_cast<uint64_t>(Candidate));
      }

      const ELFSection *Linked = Owning->getLink();
      const uint64_t FallbackKey = Linked ? Linked->getAddr() : MaxSortKey;
      std::stable_sort(Pieces.begin(), Pieces.end(),
                       [&](const EXIDXPiece &A, const EXIDXPiece &B) {
                         uint64_t KeyA = SortKeys.lookup(A.InputOffset);
                         uint64_t KeyB = SortKeys.lookup(B.InputOffset);
                         if (KeyA == MaxSortKey)
                           KeyA = FallbackKey;
                         if (KeyB == MaxSortKey)
                           KeyB = FallbackKey;
                         if (KeyA != KeyB)
                           return KeyA < KeyB;
                         return OriginalOrder.lookup(A.InputOffset) <
                                OriginalOrder.lookup(B.InputOffset);
                       });

      uint64_t FragKey = MaxSortKey;
      for (const EXIDXPiece &P : Pieces)
        FragKey = std::min(FragKey, SortKeys.lookup(P.InputOffset));
      if (FragKey == MaxSortKey) {
        const ELFSection *Linked = Owning->getLink();
        FragKey = Linked ? Linked->getAddr() : MaxSortKey;
      }
      FragSortKeys[F] = FragKey;
    }

    if (!SawEXIDXFrag)
      continue;

    std::stable_sort(S->getFragmentList().begin(), S->getFragmentList().end(),
                     [&](Fragment *A, Fragment *B) {
                       const bool AIsEXIDX = EXIDXFragSet.contains(A);
                       const bool BIsEXIDX = EXIDXFragSet.contains(B);
                       if (AIsEXIDX && BIsEXIDX) {
                         const uint64_t KeyA = FragSortKeys.lookup(A);
                         const uint64_t KeyB = FragSortKeys.lookup(B);
                         if (KeyA != KeyB)
                           return KeyA < KeyB;
                       }
                       return OriginalFragOffsets.lookup(A) <
                              OriginalFragOffsets.lookup(B);
                     });

    // Record the minimum key for this rule so we can sort rules below.
    uint64_t RuleMinKey = MaxSortKey;
    for (const auto &KV : FragSortKeys)
      RuleMinKey = std::min(RuleMinKey, KV.second);
    RuleKey[In] = RuleMinKey;
  }

  std::stable_sort(O->begin(), O->end(),
                   [&](RuleContainer *A, RuleContainer *B) {
                     const uint64_t KeyA = RuleKey.lookup(A);
                     const uint64_t KeyB = RuleKey.lookup(B);
                     if (KeyA != KeyB)
                       return KeyA < KeyB;
                     return false;
                   });

  // The sentinel needs to be kept after the last rule
  // as required by the ARM EHABI table layout.
  if (SentinelFrag) {
    ELFSection *TargetSection = nullptr;
    for (auto It = O->end(); It != O->begin();) {
      ELFSection *Section = (*--It)->getSection();
      if (!Section || Section->isIgnore() || Section->isDiscard())
        continue;
      if (std::any_of(Section->getFragmentList().begin(),
                      Section->getFragmentList().end(), [&](Fragment *F) {
                        return EXIDXFragSet.contains(F) && !F->isNull() &&
                               F->getSize();
                      })) {
        TargetSection = Section;
        break;
      }
    }

    ELFSection *OwningSection = SentinelFrag->getOwningSection();
    RuleContainer *CurrentRule =
        OwningSection ? OwningSection->getMatchedLinkerScriptRule() : nullptr;
    if (CurrentRule && TargetSection &&
        CurrentRule->getSection()->removeFragment(SentinelFrag)) {
      TargetSection->addFragment(SentinelFrag);
      OwningSection->setMatchedLinkerScriptRule(
          TargetSection->getMatchedLinkerScriptRule());
    }
  }

  Fragment *FirstEXIDXFrag = nullptr;
  Fragment *LastEXIDXFrag = nullptr;
  uint32_t PrevUnwind = 0;
  const EXIDXFragment *PrevEXIDXFragment = nullptr;
  uint32_t PrevEXIDXInputOffset = 0;
  const bool ShouldMerge = !getConfig().isLinkPartial() &&
                           getConfig().getOptions().getMergeEXIDXEntries();
  const bool RecordLastLinkedSection = !EXIDXLastLinkedSection;
  for (auto &In : *O) {
    ELFSection *S = In->getSection();
    if (!S)
      continue;
    const bool IsLive = !S->isIgnore() && !S->isDiscard();
    for (Fragment *F : S->getFragmentList()) {
      if (!EXIDXFragSet.contains(F)) {
        if (IsLive && ShouldMerge && F->getSize()) {
          PrevUnwind = 0;
          PrevEXIDXFragment = nullptr;
        }
        continue;
      }

      auto *EXIDX = cast<EXIDXFragment>(F);
      ELFSection *Owning = EXIDX->getOwningSection();
      auto &Pieces = EXIDX->getPieces();

      // Keep the linked output section of the original final EXIDX fragment.
      // Deduplication can remove every entry from that fragment.
      if (IsLive && RecordLastLinkedSection && !Pieces.empty() && Owning) {
        if (ELFSection *InputLink = Owning->getLink())
          EXIDXLastLinkedSection = InputLink->getOutputELFSection();
      }

      if (IsLive && ShouldMerge) {
        llvm::DenseMap<uint32_t, Relocation *> EntryRelocations;
        for (Relocation *R : Owning->getRelocations()) {
          if (!R || !R->getTargetRef() || R->getTargetRef()->isNull() ||
              R->getTargetRef()->getFragment() != EXIDX ||
              R->getType() == llvm::ELF::R_ARM_NONE)
            continue;
          EntryRelocations.try_emplace(EXIDX->getRelocationInputOffset(R), R);
        }

        llvm::SmallVector<uint32_t, 4> RemovedOffsets;
        for (const EXIDXPiece &Piece : Pieces) {
          uint32_t Unwind = 0;
          if (!EXIDX->getUnwindWord(Piece, Unwind) || isExtabRef(Unwind)) {
            PrevUnwind = 0;
            PrevEXIDXFragment = nullptr;
            continue;
          }
          if (PrevUnwind == Unwind) {
            Relocation *EntryRelocation =
                EntryRelocations.lookup(Piece.InputOffset);
            ResolveInfo *Sym =
                EntryRelocation ? EntryRelocation->getSymInfo() : nullptr;
            int64_t addend = EntryRelocation ? EntryRelocation->getAddend() : 0;
            if (EntryRelocation &&
                EntryRelocation->getType() == llvm::ELF::R_ARM_PREL31)
              addend += llvm::SignExtend64<31>(EntryRelocation->getTarget());
            EXIDX->addDeduplicatedPiece(Piece, PrevEXIDXFragment,
                                        PrevEXIDXInputOffset, Unwind, Sym,
                                        addend);
            RemovedOffsets.push_back(Piece.InputOffset);
            continue;
          }
          PrevUnwind = Unwind;
          PrevEXIDXFragment = EXIDX;
          PrevEXIDXInputOffset = Piece.InputOffset;
        }
        if (!RemovedOffsets.empty())
          EXIDX->removePieces(RemovedOffsets);
      }

      if (IsLive && !F->isNull() && F->getSize()) {
        if (!FirstEXIDXFrag)
          FirstEXIDXFrag = F;
        LastEXIDXFrag = F;
      }

      // Relocations use input section offsets while pieces are sorted.
      // Translate them after duplicate pieces have been removed.
      if (!Owning)
        continue;
      for (Relocation *R : Owning->getRelocations()) {
        if (!R || !R->getTargetRef() || R->getTargetRef()->isNull() ||
            R->getTargetRef()->getFragment() != EXIDX)
          continue;
        uint32_t NewOffset =
            EXIDX->translateInputOffset(EXIDX->getRelocationInputOffset(R));
        R->getTargetRef()->setOffset(NewOffset);
      }
    }
  }

  // All input .ARM.exidx sections in this output section share one sh_link.
  // Select it from the first fragment after EXIDX sorting, rather than from
  // the iteration order of m_EXIDXFragments (an unordered DenseMap).
  if (!getConfig().isLinkPartial() && FirstEXIDXFrag) {
    auto *FirstEXIDX = dyn_cast<EXIDXFragment>(FirstEXIDXFrag);
    ELFSection *OwningSection = FirstEXIDX->getOwningSection();
    ELFSection *InputLink = OwningSection ? OwningSection->getLink() : nullptr;
    ELFSection *OutputLink =
        InputLink ? InputLink->getOutputELFSection() : nullptr;
    if (OutputLink)
      E->setLink(OutputLink);
  }

  // GNU ld omits the sentinel when the final entry is CANTUNWIND.
  if (SentinelFrag) {
    bool NeedsSentinel = false;
    if (auto *LastEXIDX = dyn_cast_or_null<EXIDXFragment>(LastEXIDXFrag)) {
      const auto &Pieces = LastEXIDX->getPieces();
      uint32_t Unwind = 0;
      NeedsSentinel = !Pieces.empty() &&
                      LastEXIDX->getUnwindWord(Pieces.back(), Unwind) &&
                      Unwind != ARM::EHABI::EXIDX_CANTUNWIND;
    }
    SentinelFrag->setActive(NeedsSentinel);
  }

  evaluateAssignments(O);

  if (SentinelFrag && SentinelFrag->getSize() && EXIDXLastLinkedSection)
    SentinelFrag->setTargetAddr(EXIDXLastLinkedSection->getAddr() +
                                EXIDXLastLinkedSection->getSize());

  if (EXIDXStartSymbol && FirstEXIDXFrag)
    EXIDXStartSymbol->setFragmentRef(make<FragmentRef>(*FirstEXIDXFrag, 0));
  // __exidx_end points past the sentinel (the true end of the EXIDX table).
  if (EXIDXEndSymbol && SentinelFrag && SentinelFrag->getSize()) {
    EXIDXEndSymbol->setFragmentRef(
        make<FragmentRef>(*SentinelFrag, SentinelFrag->getSize()));
  } else if (EXIDXEndSymbol && LastEXIDXFrag) {
    EXIDXEndSymbol->setFragmentRef(
        make<FragmentRef>(*LastEXIDXFrag, LastEXIDXFrag->getSize()));
  }

  return O->getSection()->getSize() != OriginalSize;
}

bool ARMGNULDBackend::readSection(InputFile &LinkInput, ELFSection *S) {
  // Keep one EXIDX fragment per section and track entry offsets as pieces.
  if (S->isEXIDX()) {
    llvm::StringRef Region = LinkInput.getSlice(S->getOffset(), S->getSize());
    EXIDXFragment *EXIDX = make<EXIDXFragment>(Region, S, S->getAddrAlign());
    EXIDXFragments[S] = EXIDX;
    LayoutInfo *layoutInfo = getModule().getLayoutInfo();
    S->addFragment(EXIDX);
    for (uint32_t i = 0; i < S->getSize(); i += 8) {
      const uint32_t PieceSize =
          (S->getSize() - i >= 8) ? 8 : (S->getSize() - i);
      EXIDX->addPiece({i, PieceSize});
    }
    if (layoutInfo)
      layoutInfo->recordFragment(&LinkInput, S, EXIDX);
    return true;
  }
  if (S->getType() == llvm::ELF::SHT_ARM_ATTRIBUTES) {
    llvm::StringRef Region = LinkInput.getSlice(S->getOffset(), S->getSize());
    if (!AttributeFragment) {
      createAttributeSection(S->getFlags(), S->getAddrAlign());
      ELFSection *Section = getARMAttributeSection();
      AttributeFragment = make<ARMAttributeFragment>(Section);
      Section->addFragment(AttributeFragment);
      LayoutInfo *layoutInfo = getModule().getLayoutInfo();
      if (layoutInfo)
        layoutInfo->recordFragment(Section->getInputFile(), Section,
                                   AttributeFragment);
    }
    AttributeFragment->updateAttributes(Region, getModule(),
                                        llvm::dyn_cast<ObjectFile>(&LinkInput),
                                        getConfig());
    updateFloatABIFlag();
    return getARMAttributeSection() != nullptr;
  }
  return GNULDBackend::readSection(LinkInput, S);
}

void ARMGNULDBackend::updateFloatABIFlag() {
  uint64_t Flag = llvm::ELF::EF_ARM_ABI_FLOAT_SOFT;
  if (AttributeFragment->getVFPArgKind() == ARMVFPArgKind::VFP)
    Flag = llvm::ELF::EF_ARM_ABI_FLOAT_HARD;

  static_cast<ARMInfo &>(getInfo()).setFloatABIFlag(Flag);
}

void ARMGNULDBackend::doPostLayout() {
  if (getConfig().isLinkPartial()) {
    eld::RegisterTimer T("Sort EXIDX Fragments if Present", "Do Post Layout",
                         getConfig().getOptions().printTimingStats());
    sortEXIDX();
  }

  GNULDBackend::doPostLayout();
}

bool ARMGNULDBackend::updateTargetSections() { return sortEXIDX(); }

void ARMGNULDBackend::initSegmentFromLinkerScript(ELFSegment *Segment) {
  ELFSegment::iterator sect = Segment->begin(), sectEnd = Segment->end();
  bool isPrevBSS = false;
  bool hasMixedBSS = false;
  ELFSection *lastMixedNonBSSSection = nullptr;

  for (sect = Segment->begin(); sect != sectEnd; ++sect) {
    ELFSection *cur = (*sect)->getSection();
    if (isPrevBSS && !cur->isNoBits()) {
      hasMixedBSS = true;
      lastMixedNonBSSSection = cur;
    }
    isPrevBSS = cur->isNoBits();
  }

  if (lastMixedNonBSSSection)
    hasMixedBSS = true;

  if (hasMixedBSS) {
    for (sect = Segment->begin(); sect != sectEnd; ++sect) {
      ELFSection *cur = (*sect)->getSection();

      if (cur == lastMixedNonBSSSection)
        break;

      if (!cur->isNoBits())
        continue;

      // Convert to PROBIT
      cur->setType(llvm::ELF::SHT_PROGBITS);
      cur->setKind(LinkerSectionKind::Regular);
      getConfig().raise(Diag::warn_mix_bss_section)
          << lastMixedNonBSSSection->getName() << cur->getName();
    }
  }
}

void ARMGNULDBackend::reserveTargetDynamicEntries() {
  getDynamicTable()->reserveOne(llvm::ELF::DT_RELCOUNT);
}

void ARMGNULDBackend::applyTargetDynamicEntries() {
  uint32_t relaCount = 0;
  for (auto &R : getRelaDyn()->getRelocations())
    if (R->getType() == llvm::ELF::R_ARM_RELATIVE)
      relaCount++;
  getDynamicTable()->applyOne(llvm::ELF::DT_RELCOUNT, relaCount);
}

void ARMGNULDBackend::defineGOTSymbol(Fragment &InputFragment) {
  // define symbol _GLOBAL_OFFSET_TABLE_
  auto SymbolName = "_GLOBAL_OFFSET_TABLE_";
  if (getGOTSymbol()) {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Unresolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                make<FragmentRef>(InputFragment, 0x0), ResolveInfo::Hidden);
  } else {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                InputFragment.getOwningSection()->getInputFile(), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                make<FragmentRef>(InputFragment, 0x0), ResolveInfo::Hidden);
  }
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  getGOTSymbol()->setShouldIgnore(false);
}

bool ARMGNULDBackend::finalizeScanRelocations() {
  Fragment *frag = nullptr;
  if (auto *GOTPLT = getGOTPLT())
    if (GOTPLT->hasSectionData())
      frag = *GOTPLT->getFragmentList().begin();
  if (frag)
    defineGOTSymbol(*frag);

  if (!getConfig().isStaticLink())
    return true;

  // For an IFunc symbol that is both referenced directly (its address is
  // taken via an absolute / PC-relative reloc, which resolves to PLT[ifunc])
  // and referenced through the GOT, we materialize a dedicated GOT slot that
  // holds the address of PLT[ifunc]. GOT references then resolve to this slot
  // rather than the GOTPLT slot, so that the GOT-loaded pointer equals the
  // direct-reference pointer (pointer equality).
  if (!getPLT())
    return true;

  for (Fragment *F : getPLT()->getFragmentList()) {
    auto *plt = llvm::dyn_cast<ARMPLT>(F);
    if (!plt)
      continue;
    ResolveInfo *symInfo = plt->getSymInfo();
    if (!symInfo || !symInfo->isIFunc() || !symInfo->hasIFuncDirectRef() ||
        !symInfo->hasIFuncNeedsGOT())
      continue;
    ARMGOT *G = createGOT(GOT::Regular, symInfo);
    FragmentRef *PLTFragRef = make<FragmentRef>(*plt, 0);
    Relocation *r = Relocation::Create(llvm::ELF::R_ARM_ABS32, 32,
                                       make<FragmentRef>(*G, 0), 0);
    getGOT()->addRelocation(r);
    r->modifyRelocationFragmentRef(PLTFragRef);
    // createGOT(GOT::Regular, ...) already calls recordGOT for symInfo.
    symInfo->setReserved(symInfo->reserved() | Relocator::ReserveGOT);
  }
  return true;
}

eld::Expected<uint64_t>
ARMGNULDBackend::emitSection(ELFSection *RelocSection,
                             MemoryRegion &pRegion) const {
  return GNULDBackend::emitSection(RelocSection, pRegion);
}

/// finalizeSymbol - finalize the symbol value
bool ARMGNULDBackend::finalizeTargetSymbols() { return true; }

void ARMGNULDBackend::finalizeBeforeWrite() {
  // Update __RWPI_BASE__
  if (RWPIBaseSymbol && SBRELSegment)
    RWPIBaseSymbol->setValue(SBRELSegment->getVaddr());
  GNULDBackend::finalizeBeforeWrite();
}

bool ARMGNULDBackend::DoesOverrideMerge(ELFSection *RelocSection) const {
  if (RelocSection->getKind() == LinkerSectionKind::Internal)
    return false;
  if (RelocSection->getType() == llvm::ELF::SHT_ARM_ATTRIBUTES)
    return true;
  if (getModule().getScript().getLinkerScriptHasSectionsCommand())
    return false;
  if (getConfig().isLinkPartial())
    return false;
  switch (RelocSection->getType()) {
  case llvm::ELF::SHT_ARM_ATTRIBUTES:
  case llvm::ELF::SHT_ARM_EXIDX:
    return true;
  }
  return false;
}

ELFSection *ARMGNULDBackend::mergeSection(ELFSection *RelocSection) {
  switch (RelocSection->getType()) {
  case llvm::ELF::SHT_ARM_ATTRIBUTES:
    return getARMAttributeSection();
  case llvm::ELF::SHT_ARM_EXIDX: {
    const InputFile *inputFile = RelocSection->getInputFile();
    if (inputFile && inputFile->getInput()->getAttribute().isJustSymbols())
      return nullptr;
    if (!RelocSection->getLink() && RelocSection->getInputFile())
      getConfig().raise(Diag::warn_armexidx_no_link)
          << RelocSection->getInputFile()->getInput()->getName()
          << RelocSection->getName();
    else if (RelocSection->getLink()->isIgnore()) {
      // if the target section of the .ARM.exidx is Ignore, then it should be
      // ignored as well
      RelocSection->setKind(LinkerSectionKind::Ignore);
      return nullptr;
    }
    ObjectBuilder builder(getConfig(), getModule());
    ELFSection *Section = getEXIDXSection();
    if (builder.moveSection(RelocSection, Section)) {
      RelocSection->setMatchedLinkerScriptRule(
          Section->getMatchedLinkerScriptRule());
      RelocSection->setOutputSection(Section->getOutputSection());
      builder.updateSectionFlags(Section, RelocSection);
    }
    return Section;
  }
  }
  return nullptr;
}

void ARMGNULDBackend::setUpReachedSectionsForGC(
    GarbageCollection::SectionReachedListMap &SectReachedListMap) const {
  // traverse all the input relocations to find the relocation sections applying
  // .ARM.exidx sections
  Module::const_obj_iterator input, inEnd = getModule().objEnd();
  for (input = getModule().objBegin(); input != inEnd; ++input) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*input);
    if (!ObjFile)
      continue;
    for (auto &reloc_sect : ObjFile->getRelocationSections()) {
      // bypass the discarded relocation section
      // 1. its section kind is changed to Ignore. (The target section is a
      // discarded group section.)
      // 2. it has no reloc data. (All symbols in the input relocs are in the
      // discarded group sections)
      ELFSection *apply_sect =
          llvm::dyn_cast_or_null<ELFSection>(reloc_sect->getLink());
      if (reloc_sect->isIgnore())
        continue;
      if (!apply_sect)
        continue;

      if (apply_sect->getOutputSection() &&
          apply_sect->getOutputSection()->isDiscard())
        continue;

      if (apply_sect->isEXIDX()) {
        // 1. set up the reference according to relocations
        bool add_first = false;
        GarbageCollection::SectionListTy *reached_sects = nullptr;
        for (auto &reloc : reloc_sect->getLink()->getRelocations()) {
          ResolveInfo *sym = reloc->getSymInfo();
          // only the target symbols defined in the input fragments can make the
          // reference
          if (nullptr == sym)
            continue;
          if (!sym->isDefine() || !sym->getOutputSymbol()->hasFragRef())
            continue;

          // only the target symbols defined in the concerned sections can make
          // the reference
          ELFSection *target_sect = sym->getOwningSection();
          if (target_sect->getKind() != LinkerSectionKind::Regular &&
              target_sect->isNoBits())
            continue;

          // setup the reached list, if we first add the element to reached list
          // of this section, create an entry in ReachedSections map
          if (!add_first) {
            reached_sects = &SectReachedListMap.getReachedList(*apply_sect);
            add_first = true;
          }
          reached_sects->insert(target_sect);
        }
        reached_sects = nullptr;
        add_first = false;
        // 2. set up the reference from XXX to .ARM.exidx.XXX
        assert(apply_sect->getLink() != nullptr);
        SectReachedListMap.addReference(*apply_sect->getLink(), *apply_sect);
      }
    }
  }
}

unsigned int
ARMGNULDBackend::getTargetSectionOrder(const ELFSection &SectionHeader) const {
  if (SectionHeader.getName() == ".got") {
    if (getConfig().getOptions().hasNow())
      return SHO_RELRO;
    return SHO_NON_RELRO_FIRST;
  }

  if (SectionHeader.getName() == ".got.plt") {
    if (getConfig().getOptions().hasNow())
      return SHO_RELRO;
    return SHO_NON_RELRO_FIRST;
  }

  if (SectionHeader.getName() == ".plt")
    return SHO_PLT;

  if (SectionHeader.isEXIDX() || SectionHeader.getName() == ".ARM.extab")
    // put ARM.exidx and ARM.extab in the same order of .eh_frame
    return SHO_EXCEPTION;

  return SHO_UNDEFINED;
}

Stub *ARMGNULDBackend::getBranchIslandStub(Relocation *Reloc,
                                           int64_t TargetValue) const {

  assert(getStubFactory() != nullptr);
  if (Reloc->shouldUsePLTAddr())
    TargetValue = getPLTAddr(Reloc->getSymInfo());
  for (auto &i : getStubFactory()->getAllStubs()) {
    if (i->isNeeded(Reloc, TargetValue, getModule(), getConfig()))
      return i;
  }
  return nullptr;
}

void ARMGNULDBackend::mayBeRelax(int, bool &Finished) {
  if (getConfig().getOptions().getNoTrampolines()) {
    Finished = true;
    return;
  }
  assert(nullptr != getStubFactory() && nullptr != getBRIslandFactory());
  Finished = true;

  // check branch relocs and create the related stubs if needed
  Module::obj_iterator input, inEnd = getModule().objEnd();
  for (input = getModule().objBegin(); input != inEnd; ++input) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*input);
    if (!ObjFile)
      continue;
    for (auto &rs : ObjFile->getRelocationSections()) {
      if (rs->isIgnore())
        continue;
      for (auto &reloc : rs->getLink()->getRelocations()) {
        // Undef weak call is converted to NOP, no need for any stubs
        if (reloc->getSymInfo()->isWeak() && reloc->getSymInfo()->isUndef() &&
            !reloc->getSymInfo()->isDyn() &&
            !(reloc->getSymInfo()->reserved() & Relocator::ReservePLT))
          continue;

        switch (reloc->getType()) {
        case llvm::ELF::R_ARM_PC24:
        case llvm::ELF::R_ARM_CALL:
        case llvm::ELF::R_ARM_JUMP24:
        case llvm::ELF::R_ARM_PLT32:
        case llvm::ELF::R_ARM_THM_CALL:
        case llvm::ELF::R_ARM_THM_JUMP24:
        case llvm::ELF::R_ARM_THM_XPC22:
        case llvm::ELF::R_ARM_THM_JUMP19: {
          Relocation *relocation = llvm::cast<Relocation>(reloc);
          if (relocation->getSymInfo()->isUndef() &&
              (relocation->getSymInfo()->reserved() & Relocator::ReservePLT) ==
                  0)
            continue;
          std::pair<BranchIsland *, bool> branchIsland =
              getStubFactory()->create(*relocation, // relocation
                                       *getModule().getIRBuilder(),
                                       *getBRIslandFactory(), *this,
                                       getConfig());
          if (branchIsland.first && !branchIsland.second) {
            switch (getConfig().getOptions().getStripSymbolMode()) {
            case GeneralOptions::StripAllSymbols:
            case GeneralOptions::StripLocals:
              break;
            default: {
              // a stub symbol should be local
              ELFSection &symtab = *getSymTab();
              ELFSection &strtab = *getStrTab();

              // increase the size of .symtab and .strtab if needed
              symtab.setSize(symtab.getSize() + sizeof(llvm::ELF::Elf32_Sym));
              symtab.setInfo(symtab.getInfo() + 1);
              strtab.setSize(strtab.getSize() +
                             branchIsland.first->getSymInfo()->getNameSize() +
                             1);
            }
            } // end of switch
            Finished = false;
          }
        } break;

        default:
          break;
        }
      }
    }
  }
}

/// initTargetStubs
bool ARMGNULDBackend::initTargetStubs() {
  StubFactory *factory = getStubFactory();
  if (nullptr != factory) {
    uint32_t type = VENEER_ABS;
    if (getConfig().isSharedLibraryOrPIE() ||
        getConfig().getOptions().getPicVeneer())
      type = VENEER_PIC;
    else if (getConfig().getOptions().getUseMovVeneer())
      type = VENEER_MOV;

    factory->registerStub(make<ARMToARMStub>(type, this));
    factory->registerStub(make<ARMToTHMStub>(type, this));

    if (!isMicroController())
      factory->registerStub(make<THMToTHMStub>(type, this));
    else {
      if (canUseMovTMovW())
        factory->registerStub(make<THMToTHMStub>(VENEER_MOV, this));
      else
        factory->registerStub(make<THMToTHMStub>(VENEER_THUMB1, this));
    }

    factory->registerStub(make<THMToARMStub>(type, this));
    return true;
  }
  return false;
}

/// doCreateProgramHdrs - backend can implement this function to create the
/// target-dependent segments
void ARMGNULDBackend::doCreateProgramHdrs() {
  ELFSection *exidx =
      getModule().getScript().getSectionMap().find(llvm::ELF::SHT_ARM_EXIDX);
  if (nullptr != exidx && 0x0 != exidx->getSize()) {
    // make PT_ARM_EXIDX
    ELFSegment *exidx_seg =
        make<ELFSegment>(llvm::ELF::PT_ARM_EXIDX, llvm::ELF::PF_R);
    getELFSegmentTable().addSegment(exidx_seg);
    exidx_seg->setAlign(exidx->getAddrAlign());
    exidx_seg->append(exidx->getOutputSection());
  }
}

int ARMGNULDBackend::getNumReservedSegments() const {
  ELFSegment *exidx_segment =
      getELFSegmentTable().find(llvm::ELF::PT_ARM_EXIDX);
  if (exidx_segment)
    return GNULDBackend::getNumReservedSegments();
  int numReservedSegments = 0;
  ELFSection *exidx =
      getModule().getScript().getSectionMap().find(llvm::ELF::SHT_ARM_EXIDX);
  if (nullptr != exidx && 0x0 != exidx->getSize())
    ++numReservedSegments;
  return numReservedSegments + GNULDBackend::getNumReservedSegments();
}

void ARMGNULDBackend::addTargetSpecificSegments() {
  ELFSegment *exidx_segment =
      getELFSegmentTable().find(llvm::ELF::PT_ARM_EXIDX);
  if (exidx_segment)
    return;
  doCreateProgramHdrs();
}

uint64_t ARMGNULDBackend::getSectLink(const ELFSection *S) const {
  if (S->isEXIDX() && S->getLink())
    return S->getLink()->getIndex();
  return GNULDBackend::getSectLink(S);
}

Relocation::Type ARMGNULDBackend::getCopyRelType() const {
  return llvm::ELF::R_ARM_COPY;
}

bool ARMGNULDBackend::ltoCallExternalAssembler(const std::string &Input,
                                               std::string RelocModel,
                                               const std::string &Output) {
  bool traceLTO = getConfig().getOptions().traceLTO();

  // Invoke assembler.
  std::string assembler = "clang";
  std::vector<StringRef> assemblerArgs;

  llvm::ErrorOr<std::string> assemblerPath =
      llvm::sys::findProgramByName(assembler);
  if (!assemblerPath) {
    // Look for the assembler within the folder where the linker is
    std::string apath = getConfig().getOptions().getLinkerPath();
    apath += "/" + assembler;
    if (!llvm::sys::fs::exists(apath))
      return false;
    else
      assemblerPath = apath;
  }
  std::string cpu = "-mcpu=" + getConfig().getTargetOptions().getTargetCPU();
  assemblerArgs.push_back(assemblerPath->c_str());
  assemblerArgs.push_back("-cc1as");
  assemblerArgs.push_back("-triple");
  assemblerArgs.push_back("armv4t--linux-gnueabi");
  assemblerArgs.push_back("-filetype");
  assemblerArgs.push_back("obj");
  assemblerArgs.push_back("-mrelax-all");
  if (!RelocModel.empty()) {
    assemblerArgs.push_back("-mrelocation-model");
    assemblerArgs.push_back(RelocModel.c_str());
  }
  // Do target feature
  std::vector<std::string> featureStrings;
  if (getConfig().getOptions().codegenOpts()) {
    for (auto ai : getConfig().getOptions().getCodeGenOptionRange()) {
      if (ai.compare(0, 7, "-mattr=") != 0)
        continue;

      llvm::StringRef feature = Saver.save(ai.substr(7));
      featureStrings.push_back(feature.str());
      assemblerArgs.push_back("-target-feature");
      assemblerArgs.push_back(feature.data());
    }
  }

  assemblerArgs.push_back(Input.c_str());
  assemblerArgs.push_back("-o");
  assemblerArgs.push_back(Output.c_str());

  if (traceLTO) {
    std::stringstream ss;
    for (auto s : assemblerArgs) {
      if (s.data())
        ss << s.data() << " ";
    }
    getConfig().raise(Diag::process_launch) << ss.str();
  }

  return !(llvm::sys::ExecuteAndWait(assemblerPath->c_str(), assemblerArgs));
}

// Create GOT entry.
ARMGOT *ARMGNULDBackend::createGOT(GOT::GOTType T, ResolveInfo *R,
                                   bool SkipPLTRef) {
  traceGOTCreation(T, R);
  // If we are creating a GOT, always create a .got.plt.
  if (!getGOTPLT()->hasFragments()) {
    // TODO: This should be GOT0, not GOTPLT0.
    LDSymbol *Dynamic = getModule().getNamePool().findSymbol("_DYNAMIC");
    ARMGOTPLT0::Create(getGOTPLT(),
                       Dynamic ? Dynamic->getResolveInfo() : nullptr);
  }

  ARMGOT *G = nullptr;
  bool GOT = true;
  switch (T) {
  case GOT::Regular:
    G = ARMGOT::Create(getGOT(), R);
    break;
  case GOT::GOTPLT0:
    G = llvm::dyn_cast<ARMGOT>(*getGOTPLT()->getFragmentList().begin());
    GOT = false;
    break;
  case GOT::GOTPLTN: {
    // Fill GOT PLT slots with address of PLT0.
    // If the symbol is IRELATIVE, the PLT slot contains the relative symbol
    // value. No need to fill the GOT slot with PLT0.
    // No PLT0 for immediate binding.
    Fragment *F = SkipPLTRef ? nullptr : *getPLT()->getFragmentList().begin();
    G = ARMGOTPLTN::Create(getGOTPLT(), R, F);
    GOT = false;
    break;
  }
  case GOT::TLS_GD:
    G = ARMGDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_LD:
    G = ARMLDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_IE:
    G = ARMIEGOT::Create(getGOT(), R);
    break;
  default:
    assert(0);
    break;
  }
  if (R) {
    if (GOT) {
      reportErrorIfGOTIsDiscarded(R);
      recordGOT(R, G);
    } else {
      reportErrorIfGOTPLTIsDiscarded(R);
      recordGOTPLT(R, G);
    }
  }
  return G;
}

// Record GOT entry.
void ARMGNULDBackend::recordGOT(ResolveInfo *I, ARMGOT *G) {
  GOTEntries[I] = G;
}

// Record GOTPLT entry.
void ARMGNULDBackend::recordGOTPLT(ResolveInfo *I, ARMGOT *G) {
  GOTPLTEntries[I] = G;
}

// Find an entry in the GOT.
ARMGOT *ARMGNULDBackend::findEntryInGOT(ResolveInfo *I) const {
  auto Entry = GOTEntries.find(I);
  if (Entry == GOTEntries.end())
    return nullptr;
  return Entry->second;
}

int64_t ARMGNULDBackend::getPLTAddr(ResolveInfo *Info) const {
  auto slot = findEntryInPLT(Info);
  assert(slot != nullptr && "Requested PLT for unreserved slot");
  return slot->getAddr(getConfig().getDiagEngine());
}

// Create PLT entry.
ARMPLT *ARMGNULDBackend::createPLT(ResolveInfo *R, bool isIRelative) {
  bool hasNow = getConfig().getOptions().hasNow();
  tracePLTCreation(R);

  reportErrorIfPLTIsDiscarded(R);

  // If there is no entries GOTPLT and PLT, we dont have a PLT0.
  if (!getPLT()->hasFragments()) {
    ARMPLT0::Create(*getModule().getIRBuilder(),
                    createGOT(GOT::GOTPLT0, nullptr), getPLT(), nullptr);
  }
  ARMPLT *P = ARMPLTN::Create(*getModule().getIRBuilder(),
                              createGOT(GOT::GOTPLTN, R, hasNow || isIRelative),
                              getPLT(), R);
  // init the corresponding rel entry in .rel.plt
  Relocation *rel_entry = getRelaPLT()->createOneReloc();
  rel_entry->setType(isIRelative ? llvm::ELF::R_ARM_IRELATIVE
                                 : llvm::ELF::R_ARM_JUMP_SLOT);
  rel_entry->setTargetRef(make<FragmentRef>(*P->getGOT(), 0));
  if (isIRelative)
    P->getGOT()->setValueType(GOT::SymbolValue);
  rel_entry->setSymInfo(R);
  if (R)
    recordPLT(R, P);
  return P;
}

// Record GOT entry.
void ARMGNULDBackend::recordPLT(ResolveInfo *I, ARMPLT *P) {
  PLTEntries[I] = P;
}

// Find an entry in the GOT.
ARMPLT *ARMGNULDBackend::findEntryInPLT(ResolveInfo *I) const {
  auto Entry = PLTEntries.find(I);
  if (Entry == PLTEntries.end())
    return nullptr;
  return Entry->second;
}

bool ARMGNULDBackend::canRewriteToBLX() const {
  // We always rewrite the instruction to BLX except for cases if
  // microcontroller
  return AttributeFragment && !AttributeFragment->isCPUProfileMicroController();
}

bool ARMGNULDBackend::isMicroController() const {
  llvm::StringRef CPUName = getConfig().getTargetOptions().getTargetCPU();
  return CPUName.equals_insensitive("cortex-m0") ||
         (AttributeFragment &&
          AttributeFragment->isCPUProfileMicroController());
}

bool ARMGNULDBackend::isJ1J2BranchEncoding() const {
  return AttributeFragment && AttributeFragment->hasJ1J2Encoding();
}

bool ARMGNULDBackend::canUseMovTMovW() const {
  return AttributeFragment && AttributeFragment->hasMovtMovW();
}

void ARMGNULDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

bool ARMGNULDBackend::handleRelocation(ELFSection *Section,
                                       Relocation::Type Type, LDSymbol &Sym,
                                       uint32_t Offset,
                                       Relocation::Address Addend) {
  auto It = EXIDXFragments.find(Section);
  if (It != EXIDXFragments.end()) {
    (void)It->second->getPiece(Offset);
    Relocation *R = eld::IRBuilder::addRelocation(getRelocator(), *It->second,
                                                  Type, Sym, Offset);
    Section->addRelocation(R);
    return true;
  }
  return false;
}

void ARMGNULDBackend::setDefaultConfigs() {
  GNULDBackend::setDefaultConfigs();
  if (getConfig().getOptions().getThreadsEnabled() &&
      !getConfig().isGlobalThreadingEnabled()) {
    getConfig().disableThreadOptions(
        LinkerConfig::EnableThreadsOpt::ApplyRelocations |
        LinkerConfig::EnableThreadsOpt::LinkerRelaxation);
  }
}

namespace eld {

//===----------------------------------------------------------------------===//
/// createARMLDBackend - the help function to create corresponding ARMLDBackend
///
GNULDBackend *createARMLDBackend(LinkerConfig &Config, Module &LinkModule) {
  return make<ARMGNULDBackend>(Config, LinkModule, make<ARMInfo>(Config));
}

} // namespace eld

//===----------------------------------------------------------------------===//
// Force static initialization.
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeARMLDBackend() {
  // Register the linker backend
  eld::TargetRegistry::RegisterGNULDBackend(TheARMTarget, createARMLDBackend);
}
