//===- AArch64ErrataIslandFactory.cpp--------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "AArch64ErrataIslandFactory.h"
#include "AArch64InsnHelpers.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/Fragment.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Target/Relocator.h"
#include <sstream>

using namespace eld;

//===----------------------------------------------------------------------===//
// AArch64ErrataIslandFactory
//===----------------------------------------------------------------------===//

/// ctor
AArch64ErrataIslandFactory::AArch64ErrataIslandFactory(
    const LinkerConfig &Config)
    : Config(Config) {}

AArch64ErrataIslandFactory::~AArch64ErrataIslandFactory() {}

/// createAArch64ErrataIsland - create a errata island
BranchIsland *AArch64ErrataIslandFactory::createAArch64ErrataIsland(
    Fragment *Frag, uint32_t Offset, Stub *Prototype, eld::IRBuilder &Builder) {
  LayoutInfo *LayoutInfo = Builder.getModule().getLayoutInfo();
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  ELFSection *OutputELFSection = Frag->getOutputELFSection();

  Stub *clone = Prototype->clone(nullptr, nullptr, nullptr, Config);

  BranchIsland *island = make<BranchIsland>(clone);

  NumAArch64ErrataIsland++;

  std::stringstream ss;

  ss << "__errata_stub__#" << NumAArch64ErrataIsland << "_for_"
     << OutputELFSection->getName().str();

  std::string name(ss.str());

  InputFile *TrampolineInput = Builder.getModule().getInternalInput(
      Module::InternalInputType::Trampoline);

  // create LDSymbol for the stub
  LDSymbol *Symbol = Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      TrampolineInput, name, ResolveInfo::Function, ResolveInfo::Define,
      ResolveInfo::Local,
      Prototype->getSize(),      // size
      Prototype->initSymValue(), // value
      make<FragmentRef>(*clone, clone->initSymValue()), ResolveInfo::Default,
      true /* isPostLTOPhase */);
  Symbol->setShouldIgnore(false);
  Builder.getModule().addSymbol(Symbol->getResolveInfo());
  if (Config.getOptions().isSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(name))
    DiagEngine->raise(Diag::target_specific_symbol) << name;

  clone->setSymInfo(Symbol->getResolveInfo());

  ss.str("");
  ss << "__errata_return_" << NumAArch64ErrataIsland << "_for_"
     << OutputELFSection->getName().str();

  std::string ReturnName(ss.str());
  LDSymbol *ReturnSymbol =
      Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
          Frag->getOwningSection()->getInputFile(), ReturnName,
          ResolveInfo::Function, ResolveInfo::Define, ResolveInfo::Local,
          4, // size
          0, // value
          make<FragmentRef>(*Frag, Offset + 4), ResolveInfo::Default,
          true /* isPostLTOPhase */);
  ReturnSymbol->setShouldIgnore(false);
  Builder.getModule().addSymbol(ReturnSymbol->getResolveInfo());
  if (Config.getOptions().isSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(ReturnName))
    DiagEngine->raise(Diag::target_specific_symbol) << ReturnName;
  // Set the branch target of this cloned stub.
  for (auto *Fixup : clone->getFixups()) {

    Relocation *reloc = Relocation::Create(
        Fixup->getType(),
        Builder.getModule().getBackend().getRelocator()->getSize(
            Fixup->getType()),
        make<FragmentRef>(*clone, Fixup->getOffset()), 0);
    if (Fixup->getType() == llvm::ELF::R_AARCH64_JUMP26) {
      reloc->setSymInfo(ReturnSymbol->getResolveInfo());
      reloc->getTarget() = AArch64InsnHelpers::buildBranchInsn();
    } else
      reloc->setSymInfo(ReturnSymbol->getResolveInfo());
    island->addRelocation(*reloc);
  }
  Relocation *reloc = Relocation::Create(llvm::ELF::R_AARCH64_JUMP26, 32,
                                         make<FragmentRef>(*Frag, Offset), 0);
  reloc->setSymInfo(Symbol->getResolveInfo());
  reloc->getTarget() = AArch64InsnHelpers::buildBranchInsn();
  island->addRelocation(*reloc);

  typedef llvm::SmallVectorImpl<Fragment *>::iterator Iter;

  // Current nodes.
  Fragment *CurNode = Frag;

  RuleContainer *MatchedRule =
      CurNode->getOwningSection()->getMatchedLinkerScriptRule();
  ELFSection *MatchedSection = MatchedRule->getSection();

  auto MatchedFragments = MatchedSection->getFragmentList();
  Iter CurNodeIter =
      std::find(MatchedFragments.begin(), MatchedFragments.end(), CurNode);
  Iter EndNodeIter = MatchedFragments.end();

  int64_t FragAddr = 0;
  bool IsLastFragInSection = false;

  // Default stub offset.
  size_t StubOffset = CurNode->getOffset(DiagEngine) + CurNode->getSize();

  // If the fragment is the only fragment in the section, lets go to the end of
  // the list and try appending the stub.
  if ((CurNodeIter + 1) == EndNodeIter) {
    FragAddr = OutputELFSection->getAddr() + StubOffset;
    IsLastFragInSection = true;
  }

  // SEARCH FORWARD FOR A PLACE TO HOLD THE STUB, THATS AFTER ALL STUBS.j
  // | curNode | Align | Stub' | Align | Stub" | Align | Region |
  if (!IsLastFragInSection) {
    while (++CurNodeIter != EndNodeIter) {
      CurNode = *CurNodeIter;
      // If we reached a region fragment, we found a place to insert the
      // stub.
      if (CurNode->getKind() == Fragment::Region)
        break;
      if (CurNode->getKind() == Fragment::Stub)
        continue;
      StubOffset = CurNode->getOffset(DiagEngine);
    }
    // Fetch the address of the fragment and see if the reloc is able to reach
    // it.
    FragAddr = OutputELFSection->getAddr() + StubOffset;
  }

  int64_t RelocOffset = 0;
  // Lets use the map information to produce more diagnostics, adding
  // information to the data structures will increase memory!
  if (!Prototype->isRelocInRange(
          nullptr, FragAddr - OutputELFSection->getAddr() - Offset, RelocOffset,
          Builder.getModule(), Config)) {
    Builder.getModule().setFailure(true);
    return nullptr;
  }

  // Trampoline fragment list.
  llvm::SmallVector<Fragment *, 0> ToBeInsertedFrags;
  if (clone != nullptr)
    ToBeInsertedFrags.push_back(clone);

  if (IsLastFragInSection) {
    CurNode = MatchedSection->getBackFragment();
    CurNodeIter = MatchedSection->getFragmentList().end();
  }
  MatchedSection->splice(CurNodeIter, ToBeInsertedFrags);
  Symbol->getResolveInfo()->setResolvedOrigin(TrampolineInput);

  // Set the owning section.
  ELFSection *TrampolineInputSection =
      Builder.getModule().getLinkerScript().getSectionMap().createELFSection(
          ".text" + name, LinkerSectionKind::Regular, llvm::ELF::SHT_PROGBITS,
          MatchedSection->getFlags(), /*EntSize=*/0);
  TrampolineInputSection->setMatchedLinkerScriptRule(MatchedRule);
  TrampolineInputSection->setOutputSection(
      OutputELFSection->getOutputSection());
  clone->setOwningSection(TrampolineInputSection);

  for (auto &F : ToBeInsertedFrags)
    F->getOwningSection()->setMatchedLinkerScriptRule(MatchedRule);

  if (LayoutInfo) {
    LayoutInfo->recordFragment(TrampolineInput, clone->getOutputELFSection(),
                               clone);
    LayoutInfo->recordSymbol(clone, Symbol);
    LayoutInfo->recordTrampolines();
  }

  // FIXME : insert all trampolines and do this only once per iteration.
  Fragment *DirtyFrag = clone->getPrevNode();

  if (!DirtyFrag)
    DirtyFrag = clone;

  bool ResetSectionSize = true;

  uint64_t NewOffset = 0;
  if (auto PreviousFrag = DirtyFrag->getPrevNode())
    NewOffset = PreviousFrag->getOffset(DiagEngine) + PreviousFrag->getSize();
  // Flag thats used to check if the linker already processed the clone.
  bool SeenClone = false;
  auto MatchedFrags = MatchedSection->getFragmentList();
  for (auto i = std::find(MatchedFrags.begin(), MatchedFrags.end(), DirtyFrag),
            n = MatchedFrags.end();
       i != n; ++i) {
    auto DirtyFrag = *i;
    // There is no need to reset the section size, if any of the fragment after
    // the stub has the same offset as previous.
    if (SeenClone && (NewOffset == DirtyFrag->getOffset(DiagEngine))) {
      ResetSectionSize = false;
      break;
    }
    DirtyFrag->setOffset(NewOffset);
    // If we found a stub, we start checking for offsets after the stub.
    if (DirtyFrag == clone)
      SeenClone = true;
    NewOffset = DirtyFrag->getOffset(DiagEngine) + DirtyFrag->getSize();
  }

  if (ResetSectionSize)
    OutputELFSection->setSize(NewOffset);

  // Add the branch island to the output section.
  OutputELFSection->getOutputSection()->addBranchIsland(island);

  return island;
}
