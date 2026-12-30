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
#include "llvm/Support/Parallel.h"
#include "llvm/Support/xxhash.h"
#include <algorithm>
#include <vector>

using namespace eld;

namespace {

bool haveSameIdentity(const ELFSection &A, const ELFSection &B) {
  return A.getOutputSection() == B.getOutputSection() &&
         A.getFlags() == B.getFlags() && A.getContents() == B.getContents();
}

using SectionSymbolDefinitions =
    llvm::DenseMap<ELFSection *, llvm::SmallVector<FragmentRef *, 0>>;

/// A candidate's content hash plus its original input order. The latter keeps
/// the selected canonical section and --print-icf-sections output identical to
/// the old all-pairs implementation.
struct HashedCandidate {
  uint64_t Hash;
  size_t CandidateIndex;
};

/// A fold chosen while processing a hash bucket. Mutating sections is deferred
/// until all buckets have been examined, so buckets can be processed in
/// parallel without synchronizing section state or diagnostic output.
struct FoldAction {
  size_t CanonicalIndex;
  size_t FoldedIndex;
};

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
  if (!LinkConfig.getOptions().icfEnabled())
    return;

  // Plugins can replace symbol contents after ICF and folding could make a
  // plugin update affect multiple functions through the shared fragment.
  // TODO: Return only for plugins that may replace symbol content instead of
  // doing it for all plugins.
  if (!LinkModule.getScript().getPlugins().empty()) {
    LinkConfig.raise(Diag::warn_icf_disabled_plugins);
    return;
  }

  llvm::SmallVector<ELFSection *, 0> Candidates;
  llvm::DenseSet<ELFSection *> CandidateSet;
  for (InputFile *Input : LinkModule.getObjectList()) {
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
      collectSectionSymbolDefinitions(LinkModule, CandidateSet);

  // Hash candidate contents in parallel, then sort so comparisons are limited
  // to a hash bucket. Equality is still checked below, so a hash collision
  // cannot cause an incorrect fold.
  // Keep small candidate sets serial because the task scheduling costs can
  // outweigh the benefit of parallel analysis.
  constexpr size_t MinParallelCandidates = 1024;
  const bool UseThreads =
      LinkConfig.useThreads() && Candidates.size() >= MinParallelCandidates;
  std::vector<HashedCandidate> HashedCandidates(Candidates.size());
  auto HashCandidate = [&](size_t I) {
    HashedCandidates[I] = {llvm::xxh3_64bits(Candidates[I]->getContents()), I};
  };
  if (UseThreads) {
    llvm::parallelFor(0, Candidates.size(), HashCandidate);
  } else {
    for (size_t I = 0; I < Candidates.size(); ++I)
      HashCandidate(I);
  }
  auto CompareHashedCandidates = [](const HashedCandidate &L,
                                    const HashedCandidate &R) {
    return L.Hash != R.Hash ? L.Hash < R.Hash
                            : L.CandidateIndex < R.CandidateIndex;
  };
  if (UseThreads)
    llvm::parallelSort(HashedCandidates, CompareHashedCandidates);
  else
    llvm::sort(HashedCandidates, CompareHashedCandidates);

  struct HashBucket {
    size_t Begin;
    size_t End;
  };
  std::vector<HashBucket> Buckets;
  for (size_t Begin = 0; Begin < HashedCandidates.size();) {
    size_t End = Begin + 1;
    while (End < HashedCandidates.size() &&
           HashedCandidates[Begin].Hash == HashedCandidates[End].Hash)
      ++End;
    Buckets.push_back({Begin, End});
    Begin = End;
  }

  // Each bucket is independent. Determine its folds in parallel, but retain
  // the first candidate for every distinct identity as its canonical section.
  // This is the same selection rule as the previous input-order all-pairs
  // scan, including when equal contents have different flags or output
  // sections.
  std::vector<std::vector<FoldAction>> BucketActions(Buckets.size());
  auto AnalyzeBucket = [&](size_t BucketIndex) {
    const HashBucket &Bucket = Buckets[BucketIndex];
    std::vector<size_t> Canonicals;
    std::vector<FoldAction> &Actions = BucketActions[BucketIndex];
    for (size_t I = Bucket.Begin; I < Bucket.End; ++I) {
      size_t CandidateIndex = HashedCandidates[I].CandidateIndex;
      ELFSection *Candidate = Candidates[CandidateIndex];
      auto It = std::find_if(
          Canonicals.begin(), Canonicals.end(), [&](size_t CanonicalIndex) {
            return haveSameIdentity(*Candidates[CanonicalIndex], *Candidate);
          });
      if (It == Canonicals.end())
        Canonicals.push_back(CandidateIndex);
      else
        Actions.push_back({*It, CandidateIndex});
    }
  };
  if (UseThreads) {
    llvm::parallelFor(0, Buckets.size(), AnalyzeBucket);
  } else {
    for (size_t I = 0; I < Buckets.size(); ++I)
      AnalyzeBucket(I);
  }

  std::vector<FoldAction> Actions;
  for (const std::vector<FoldAction> &Bucket : BucketActions)
    Actions.insert(Actions.end(), Bucket.begin(), Bucket.end());
  // Preserve the old outer-loop ordering for annotations and diagnostics.
  llvm::sort(Actions, [](const FoldAction &L, const FoldAction &R) {
    return L.CanonicalIndex != R.CanonicalIndex
               ? L.CanonicalIndex < R.CanonicalIndex
               : L.FoldedIndex < R.FoldedIndex;
  });

  // Commit serially: retargeting, annotations, and diagnostics retain their
  // existing ordering and do not require concurrent container mutation.
  for (const FoldAction &Action : Actions) {
    ELFSection *Canonical = Candidates[Action.CanonicalIndex];
    ELFSection *Folded = Candidates[Action.FoldedIndex];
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
        Folded->getDecoratedName(LinkConfig.getOptions()));
    if (LinkConfig.getOptions().getPrintICFSections())
      LinkConfig.raise(Diag::trace_icf_section)
          << Folded->getOriginalInput()->getInput()->decoratedPath()
          << Folded->getDecoratedName(LinkConfig.getOptions())
          << Canonical->getOriginalInput()->getInput()->decoratedPath()
          << Canonical->getDecoratedName(LinkConfig.getOptions());
  }
}
