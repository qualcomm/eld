//===- BranchIslandFactory.cpp---------------------------------------------===//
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

#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/Fragment.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Target/Relocator.h"
#include "llvm/Support/Timer.h"
#include <sstream>
#include <string>

using namespace eld;

//===----------------------------------------------------------------------===//
// BranchIslandFactory
//===----------------------------------------------------------------------===//

/// ctor
BranchIslandFactory::BranchIslandFactory(bool MatchAddends,
                                         LinkerConfig &LinkConfig)
    : UseAddends(MatchAddends), Config(LinkConfig) {}

BranchIslandFactory::~BranchIslandFactory() = default;

/// findBranchIsland - find an already existing island if exists
///  for the relocation, that defines the symbol.
BranchIsland *BranchIslandFactory::findBranchIsland(Module &LinkModule,
                                                    Relocation &BranchReloc,
                                                    Stub *TargetStub,
                                                    int64_t Addend) {
  OutputSectionEntry *OutputSection =
      BranchReloc.targetRef()->getOutputSection();

  llvm::StringRef SymName = BranchReloc.symInfo()->name();

  if (!Config.getOptions().getNoReuseOfTrampolinesFile().empty() &&
      LinkModule.findCanReuseTrampolinesForSymbol(SymName))
    return nullptr;

  std::vector<BranchIsland *> Islands =
      OutputSection->getBranchIslandsForSymbol(BranchReloc.symInfo());

  if (!Islands.size())
    return nullptr;

  int64_t Offset = 0;
  std::vector<std::pair<BranchIsland *, int64_t>> BranchIslandWithOffsetsVector;

  for (auto &I : Islands) {
    if ((TargetStub->isRelocInRange(&BranchReloc,
                                    I->branchIslandAddr(LinkModule, Config),
                                    Offset, LinkModule, Config)) &&
        (I->canReuseBranchIsland(BranchReloc.symInfo(), Addend, UseAddends,
                                 TargetStub))) {
      BranchIslandWithOffsetsVector.push_back(std::make_pair(I, Offset));
    }
  }
  if (BranchIslandWithOffsetsVector.size()) {
    auto BranchIsland = *std::min_element(
        BranchIslandWithOffsetsVector.cbegin(),
        BranchIslandWithOffsetsVector.cend(),
        [](const auto &B1, const auto &B2) { return B1.second < B2.second; });
    return BranchIsland.first;
  }
  return nullptr;
}

/// createBranchIsland - create a branch island for the relocation.
std::pair<BranchIsland *, bool> BranchIslandFactory::createBranchIsland(
    Relocation &BranchReloc, Stub *TargetStub, eld::IRBuilder &Builder,
    const Relocator *TargetRelocator) {
  Module &LinkModule = Builder.getModule();
  LayoutInfo *LayoutInfo = Builder.getModule().getLayoutInfo();

  bool CloneFrag = false;

  Stub *Clone = nullptr;

  // May be the old trampoline generated was not reachable.
  // Lets not generate a trampoline for a trampoline :-)
  Fragment *RelocFrag = nullptr;

  if (!BranchReloc.symInfo()->isDyn() && !BranchReloc.symInfo()->isAbsolute())
    RelocFrag = BranchReloc.symInfo()->outSymbol()->fragRef()->frag();

  Fragment *TargetFrag = BranchReloc.targetRef()->frag();

  if (RelocFrag != nullptr && RelocFrag->getKind() == Fragment::Stub)
    BranchReloc.setSymInfo(((Stub *)RelocFrag)->savedSymInfo());

  ResolveInfo *RInfo = BranchReloc.symInfo();

  llvm::StringRef Str = RInfo->name();

  if (Builder.getModule().findInCopyFarCallSet(Str))
    CloneFrag = true;

  bool IsSectionRelative = (RInfo->type() == ResolveInfo::Section);

  if (!RInfo->outSymbol()->isDyn() && !BranchReloc.symInfo()->isAbsolute())
    RelocFrag = RInfo->outSymbol()->fragRef()->frag();

  ELFSection *OutputElfSection = BranchReloc.targetRef()->getOutputELFSection();
  ELFSection *TrampolineInputSection = nullptr;

  if (CloneFrag && RelocFrag && RelocFrag->getOwningSection()->hasRelocData()) {
    std::lock_guard<std::mutex> Guard(Mutex);
    Config.raise(Diag::unable_to_clone_fragment)
        << Str << BranchReloc.getSourcePath(Config.getOptions())
        << OutputElfSection->name() << "\n";
    Builder.getModule().removeFromCopyFarCallSet(Str);
    CloneFrag = false;
  }

  uint32_t RealAddend = 0;
  uint32_t RelocAddend = 0;
  {
    if (IsSectionRelative) {
      // Offset from start of packet
      RealAddend =
          TargetStub->getRealAddend(BranchReloc, Config.getDiagEngine());
      // Offset to the real symbol
      RelocAddend = BranchReloc.addend() - RealAddend;
      BranchReloc.setAddend(RealAddend);
    } else {
      assert(BranchReloc.addend() ==
             TargetStub->getRealAddend(BranchReloc, Config.getDiagEngine()));
    }
  }

  BranchIsland *Island = nullptr;
  {
    Island = findBranchIsland(Builder.getModule(), BranchReloc, TargetStub,
                              RelocAddend);
    if (Island) {
      Island->addReuse(&BranchReloc);
      return std::make_pair(Island, true);
    }
  }
  bool IsLastFragInSection = false;
  Fragment *CurNode = nullptr;
  ELFSection *MatchedSection = nullptr;
  RuleContainer *MatchedRule = nullptr;
  typedef llvm::SmallVectorImpl<Fragment *>::iterator Iter;
  Iter CurNodeIter;
  LDSymbol *Symbol = nullptr;
  InputFile *TrampolineInput = nullptr;
  int64_t FragAddr = 0;

  {
    // insert stub fragment
    TrampolineInput = Builder.getModule().getInternalInput(
        Module::InternalInputType::Trampoline);

    if (CloneFrag)
      Clone = TargetStub->clone(TrampolineInput, &BranchReloc, RelocFrag,
                                &Builder, Config);
    else
      Clone =
          TargetStub->clone(TrampolineInput, &BranchReloc, &Builder, Config);

    if (!Clone) {
      std::lock_guard<std::mutex> Guard(Mutex);
      Builder.getModule().setFailure(true);
      return std::make_pair(nullptr, false);
    }

    std::string SymbolName;
    {
      std::lock_guard<std::mutex> Guard(Mutex);
      Island = make<BranchIsland>(Clone);
      if (!CloneFrag)
        NumBranchIslands++;
      else
        NumClones++;

      // build a name for stub symbol
      SymbolName = TargetStub->getStubName(
          BranchReloc, CloneFrag, IsSectionRelative, NumBranchIslands,
          NumClones, RelocAddend, Config.useOldStyleTrampolineName());
      if (!CloneFrag) {
        uint64_t TrampolineCountToSymbol =
            OutputElfSection->getOutputSection()->getTrampolineCount(
                SymbolName);
        if (TrampolineCountToSymbol)
          SymbolName += "_" + std::to_string(TrampolineCountToSymbol);
      }

      // create LDSymbol for the stub
      Symbol = createSymbol(LinkModule, TrampolineInput, SymbolName,
                            TargetStub->size(),         // size
                            TargetStub->initSymValue(), // value
                            make<FragmentRef>(*Clone, Clone->initSymValue()));

      Symbol->setShouldIgnore(false);

      Builder.getModule().addSymbol(Symbol->resolveInfo());
    }

    Clone->setSymInfo(Symbol->resolveInfo());

    Clone->setSavedSymInfo(BranchReloc.symInfo());

    // Set the branch target of this cloned stub.
    {
      std::lock_guard<std::mutex> Guard(Mutex);
      for (auto *Fixup : Clone->fixups()) {
        Relocation *Reloc = Relocation::Create(
            Fixup->type(), TargetRelocator->getSize(Fixup->type()),
            make<FragmentRef>(*Clone, Fixup->offset()),
            Fixup->addend() + RelocAddend);
        Reloc->setSymInfo(BranchReloc.symInfo());
        Island->addRelocation(*Reloc);
      }
    }

    // Current nodes.
    CurNode = BranchReloc.targetRef()->frag();

    MatchedRule = CurNode->getOwningSection()->getMatchedLinkerScriptRule();
    MatchedSection = MatchedRule->getSection();

    auto MatchedFragments = MatchedSection->getFragmentList();
    CurNodeIter =
        std::find(MatchedFragments.begin(), MatchedFragments.end(), CurNode);
    Iter EndNodeIter = MatchedFragments.end();

    // Set the owning section.
    {
      std::lock_guard<std::mutex> Guard(Mutex);
      TrampolineInputSection =
          LinkModule.getLinkerScript().sectionMap().createELFSection(
              ".text." + SymbolName, LinkerSectionKind::Internal,
              llvm::ELF::SHT_PROGBITS, MatchedSection->getFlags(),
              /*EntSize=*/0);
      TrampolineInputSection->setMatchedLinkerScriptRule(MatchedRule);
      TrampolineInputSection->setOutputSection(
          OutputElfSection->getOutputSection());
      TrampolineInputSection->setSize(Clone->size());
      TrampolineInputSection->setInputFile(
          LinkModule.getInternalInput(Module::Trampoline));
      LinkModule.getLinker()->getObjectLinker()->addInputSection(
          TrampolineInputSection);
    }

    Clone->setOwningSection(TrampolineInputSection);

    // Default stub offset.
    size_t StubOffset =
        CurNode->getOffset(Config.getDiagEngine()) + CurNode->size();

    // If the fragment is the only fragment in the section, lets go to the end
    // of
    // the list and try appending the stub.
    if ((CurNodeIter + 1) == EndNodeIter) {
      FragAddr = OutputElfSection->addr() + StubOffset;
      IsLastFragInSection = true;
    }

    // SEARCH FORWARD FOR A PLACE TO HOLD THE STUB, THATS AFTER ALL STUBS.j
    // | curNode | Align | Stub' | Align | Stub" | Align | Region |
    if (!IsLastFragInSection) {
      bool FoundRegionFragment = false;
      Fragment *PrevNode = nullptr;
      while (++CurNodeIter != EndNodeIter) {
        CurNode = *CurNodeIter;
        // If we reached a region fragment, we found a place to insert the
        // stub.
        if (CurNode->getKind() == Fragment::Region) {
          FoundRegionFragment = true;
          if (PrevNode)
            StubOffset =
                PrevNode->getOffset(Config.getDiagEngine()) + PrevNode->size();
          break;
        }
        PrevNode = CurNode;
      }
      if (!FoundRegionFragment)
        StubOffset =
            CurNode->getOffset(Config.getDiagEngine()) + CurNode->size();
      // Fetch the address of the fragment and see if the reloc is able to reach
      // it.
      FragAddr = OutputElfSection->addr() + StubOffset;
    }

    FragAddr +=
        llvm::offsetToAlignment(FragAddr, llvm::Align(Clone->alignment()));

    int64_t Offset = 0;

    // Lets use the map information to produce more diagnostics, adding
    // information to the data structures will increase memory!
    if (!TargetStub->isRelocInRange(&BranchReloc, FragAddr, Offset, LinkModule,
                                    Config)) {
      std::lock_guard<std::mutex> Guard(Mutex);
      Config.raise(Diag::unable_to_insert_trampoline)
          << Str
          << Relocation::getFragmentPath(nullptr, TargetFrag,
                                         Config.getOptions())
          << Relocation::getFragmentPath(nullptr, RelocFrag,
                                         Config.getOptions())
          << std::string(LinkModule.getBackend().getRelocator()->getName(
                 BranchReloc.type()));
      Builder.getModule().setFailure(true);
      return std::make_pair(nullptr, false);
    }
    Clone->setOffset(FragAddr - OutputElfSection->addr());
  }
  // Trampoline fragment list.
  {
    llvm::SmallVector<Fragment *, 0> ToBeInsertedFrags;
    if (Clone != nullptr)
      ToBeInsertedFrags.push_back(Clone);

    if (IsLastFragInSection) {
      CurNode = MatchedSection->getBackFragment();
      CurNodeIter = MatchedSection->getFragmentList().end();
    }

    for (auto &F : ToBeInsertedFrags)
      F->getOwningSection()->setMatchedLinkerScriptRule(MatchedRule);

    MatchedSection->splice(CurNodeIter, ToBeInsertedFrags);
    Symbol->resolveInfo()->setResolvedOrigin(TrampolineInput);

    if (LayoutInfo && !LayoutInfo->showOnlyLayout()) {
      std::lock_guard<std::mutex> Guard(Mutex);
      LayoutInfo->recordFragment(TrampolineInput, TrampolineInputSection,
                                    Clone);
      LayoutInfo->recordSymbol(Clone, Symbol);
      LayoutInfo->recordTrampolines();
    }

    OutputElfSection->getOutputSection()->addBranchIsland(BranchReloc.symInfo(),
                                                          Island);
    Island->saveTrampolineInfo(BranchReloc, RelocAddend);

    // Add the branch island to the output section.
    ASSERT((Island->branchIslandAddr(LinkModule, Config) & ~0x1) == FragAddr,
           "Stub address not the same as island!");
  }

  return std::make_pair(Island, false);
}

LDSymbol *BranchIslandFactory::createSymbol(Module &LinkModule,
                                            InputFile *Input,
                                            const std::string &Name,
                                            ResolveInfo::SizeType Size,
                                            LDSymbol::ValueType Value,
                                            FragmentRef *TargetRef) {
  ResolveInfo *InputSymInfo = nullptr;
  InputSymInfo = LinkModule.getNamePool().createSymbol(
      Input, Name, false, ResolveInfo::Function, ResolveInfo::Define,
      ResolveInfo::Local, Size, ResolveInfo::Default, false);
  LDSymbol *OutputSym = make<LDSymbol>(InputSymInfo, false);
  InputSymInfo->setOutSymbol(OutputSym);
  OutputSym->setFragmentRef(TargetRef);
  OutputSym->setValue(Value, false);
  return OutputSym;
}
