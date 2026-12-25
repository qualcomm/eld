//===- ICF.cpp-------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
// This file implements an initial conservative version of identical code
// folding (ICF). It discovers and merges equivalent relocation-free executable
// input sections. The pass retains the first section as the canonical
// representative, moves all symbol references to that representative, and
// discards the duplicate before section merging and layout.
// The pass runs after GC and before input sections are merged into their output
// sections.
//
// FIXME: Support .llvm_addrsig-aware ICF. The symbol-index table contains
// address-significant symbols that --icf=safe must not fold.
// FIXME: Add support for relocation-aware equivalence checking.
//===----------------------------------------------------------------------===//

#include "eld/Core/ICF.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Input/ObjectFile.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"
#include <algorithm>

using namespace eld;

namespace {

bool haveSameIdentity(const ELFSection &A, const ELFSection &B) {
  return A.getOutputSection() == B.getOutputSection() &&
         A.getFlags() == B.getFlags() && A.getContents() == B.getContents();
}

using SectionSymbolDefinitions =
    llvm::DenseMap<ELFSection *, llvm::SmallVector<FragmentRef *, 0>>;

void collectSymbolDefinition(SectionSymbolDefinitions &Definitions,
                             const llvm::DenseSet<ELFSection *> &Candidates,
                             LDSymbol *InputSymbol) {
  if (!InputSymbol || InputSymbol->shouldIgnore() ||
      !InputSymbol->getResolveInfo())
    return;
  LDSymbol *Symbol = InputSymbol->getResolveInfo()->getOutputSymbol();
  if (!Symbol || Symbol->shouldIgnore() || !Symbol->hasFragRefSection())
    return;
  FragmentRef *Ref = Symbol->getFragRef();
  auto *Section =
      llvm::dyn_cast<ELFSection>(Ref->getFragment()->getOwningSection());
  if (Section && Candidates.contains(Section))
    Definitions[Section].push_back(Ref);
}

// Index symbols from live ICF candidates once so folding a section visits only
// its symbols.
SectionSymbolDefinitions collectSectionSymbolDefinitions(
    Module &Module, const llvm::DenseSet<ELFSection *> &Candidates) {
  SectionSymbolDefinitions Definitions;
  for (InputFile *Input : Module.getObjectList()) {
    auto *Object = llvm::dyn_cast<ObjectFile>(Input);
    if (!Object)
      continue;
    for (LDSymbol *Symbol : Object->getSymbols())
      collectSymbolDefinition(Definitions, Candidates, Symbol);
    for (LDSymbol *Symbol : Object->getLocalSymbols())
      collectSymbolDefinition(Definitions, Candidates, Symbol);
  }
  return Definitions;
}

// Bind every symbol defined in the Folded section to the Canonical section.
void retargetSymbols(SectionSymbolDefinitions &Definitions, ELFSection &Folded,
                     ELFSection &Canonical) {
  auto It = Definitions.find(&Folded);
  if (It == Definitions.end())
    return;
  Fragment *To = Canonical.getFrontFragment();
  for (FragmentRef *Ref : It->second)
    Ref->setFragment(To);
}

} // namespace

// Discover and fold each equivalence class in input order.
void ICF::run() {
  if (!ThisConfig.getOptions().icfEnabled())
    return;

  // Plugins can replace symbol contents after ICF and folding could make a
  // plugin update affect multiple functions through the shared fragment.
  // TODO: Return only for plugins that may replace symbol content instead of
  // doing it for all plugins.
  if (!ThisModule.getScript().getPlugins().empty()) {
    ThisConfig.raise(Diag::warn_icf_disabled_plugins);
    return;
  }

  llvm::SmallVector<ELFSection *, 0> Candidates;
  llvm::DenseSet<ELFSection *> CandidateSet;
  for (InputFile *Input : ThisModule.getObjectList()) {
    auto *Object = llvm::dyn_cast<ObjectFile>(Input);
    if (!Object)
      continue;
    for (Section *Section : Object->getSections()) {
      auto *ELF = llvm::dyn_cast<ELFSection>(Section);
      if (ELF && ELF->isEligibleForICF()) {
        Candidates.push_back(ELF);
        CandidateSet.insert(ELF);
      }
    }
  }

  SectionSymbolDefinitions Definitions =
      collectSectionSymbolDefinitions(ThisModule, CandidateSet);

  // TODO: Sort section hashes and compare groups within the same hash similar
  // to what LLD does.
  for (size_t I = 0; I < Candidates.size(); ++I) {
    ELFSection *Canonical = Candidates[I];
    if (Canonical->isFolded())
      continue;
    for (size_t J = I + 1; J < Candidates.size(); ++J) {
      ELFSection *Folded = Candidates[J];
      if (Folded->isFolded() || !haveSameIdentity(*Canonical, *Folded))
        continue;
      retargetSymbols(Definitions, *Folded, *Canonical);
      Fragment *CanonicalFragment = Canonical->getFrontFragment();
      Fragment *FoldedFragment = Folded->getFrontFragment();
      uint32_t Alignment = std::max(
          std::max(Canonical->getAddrAlign(), Folded->getAddrAlign()),
          static_cast<uint32_t>(std::max(CanonicalFragment->getAlignment(),
                                         FoldedFragment->getAlignment())));
      // Layout uses the fragment alignment, so preserve the folded section's
      // stronger requirement on the canonical fragment for retargeted symbols.
      Canonical->setAddrAlign(Alignment);
      CanonicalFragment->setAlignment(Alignment);
      Folded->setFolded();
      Folded->setKind(LinkerSectionKind::Discard);
      Canonical->addSectionAnnotation(
          "ICF folded " +
          Folded->getOriginalInput()->getInput()->decoratedPath() + ":" +
          Folded->getDecoratedName(ThisConfig.getOptions()));
      if (ThisConfig.getOptions().getPrintICFSections())
        ThisConfig.raise(Diag::trace_icf_section)
            << Folded->getOriginalInput()->getInput()->decoratedPath()
            << Folded->getDecoratedName(ThisConfig.getOptions())
            << Canonical->getOriginalInput()->getInput()->decoratedPath()
            << Canonical->getDecoratedName(ThisConfig.getOptions());
    }
  }
}
