//===- OutputSectionEntry.h------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_OBJECT_OUTPUTSECTIONENTRY_H
#define ELD_OBJECT_OUTPUTSECTIONENTRY_H

#include "eld/Fragment/MergeDataFragment.h"
#include "eld/Fragment/MergeStringFragment.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Object/SectionMap.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/OutputSectDesc.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/Support/DataTypes.h"
#include <atomic>
#include <chrono>
#include <string>
#include <vector>

namespace eld {

class BranchIsland;
class ELFSection;
class ELFSegment;
class OverlayDesc;
class OutputSectionEntry;
class RuleContainer;
class SectionMap;

class OutputSectionEntry {
public:
  typedef std::vector<RuleContainer *> InputList;
  typedef InputList::iterator iterator;
  typedef InputList::const_iterator const_iterator;
  typedef InputList::const_reference const_reference;
  typedef InputList::reference reference;

  typedef std::vector<Assignment *> SymbolAssignments;
  using PostOutputSectionAssignmentsRange =
      llvm::iterator_range<SymbolAssignments::iterator>;
  using BranchIslandsRange =
      llvm::iterator_range<std::vector<BranchIsland *>::iterator>;

  OutputSectionEntry(SectionMap *, std::string Name);
  OutputSectionEntry(SectionMap *, ELFSection *);
  OutputSectionEntry(SectionMap *, OutputSectDesc &OutputDesc);
  OutputSectionEntry(SectionMap *Parent, std::string Name,
                     LinkerSectionKind Kind, uint32_t Type, uint32_t Flags,
                     uint32_t Alignment);

  llvm::StringRef getName() const { return Name; }

  const OutputSectDesc::Prolog &getProlog() const {
    return OutputSectionDesc->getProlog();
  }
  OutputSectDesc::Prolog &getProlog() { return OutputSectionDesc->getProlog(); }

  const OutputSectDesc::Epilog &getEpilog() const {
    return OutputSectionDesc->getEpilog();
  }
  OutputSectDesc::Epilog &getEpilog() { return OutputSectionDesc->getEpilog(); }

  size_t getOrder() const { return Order; }

  bool hasOrder() const { return (Order != UINT_MAX); }

  void setOrder(size_t NewOrder) { Order = NewOrder; }

  bool hasContent() const;

  const ELFSection *getSection() const { return OutputELFSection; }
  ELFSection *getSection() { return OutputELFSection; }

  void setSection(ELFSection *Section) {
    OutputELFSection = Section;
    computeHash();
  }
  void computeHash();
  iterator begin() { return Inputs.begin(); }
  iterator end() { return Inputs.end(); }

  const_iterator begin() const { return Inputs.begin(); }
  const_iterator end() const { return Inputs.end(); }

  const InputList &getRuleContainer() const { return Inputs; }

  const_reference front() const { return Inputs.front(); }
  reference front() { return Inputs.front(); }
  const_reference back() const { return Inputs.back(); }
  reference back() { return Inputs.back(); }

  size_t size() const { return Inputs.size(); }

  bool empty() const { return Inputs.empty(); }

  bool isDiscard() const { return IsDiscard; }

  void append(RuleContainer *Input) { Inputs.push_back(Input); }

  const SymbolAssignments &getPostOutputSectionAssignments() const {
    return PostOutputSectionAssignments;
  }
  SymbolAssignments &getPostOutputSectionAssignments() {
    return PostOutputSectionAssignments;
  }

  PostOutputSectionAssignmentsRange getPostOutputSectionAssignmentRange() {
    return llvm::make_range(PostOutputSectionAssignments.begin(),
                            PostOutputSectionAssignments.end());
  }

  void movePostOutputSectionAssignments(OutputSectionEntry *Out) {
    PostOutputSectionAssignments = Out->getPostOutputSectionAssignments();
    Out->getPostOutputSectionAssignments().clear();
  }

  template <typename Func> void forEachPostOutputSectionAssignment(Func F) {
    for (auto *A : PostOutputSectionAssignments)
      F(A);
  }

  // A section may be part of multiple segments, this only returns the
  // segment where the section would get loaded.
  void setLoadSegment(ELFSegment *E) { LoadSegment = E; }

  ELFSegment *getLoadSegment() const { return LoadSegment; }

  // Set the first fragment in the output section.
  void setFirstNonEmptyRule(RuleContainer *R) { FirstNonEmptyRule = R; }

  RuleContainer *getFirstNonEmptyRule() const { return FirstNonEmptyRule; }

  Fragment *getFirstFrag() const;

  RuleContainer *getLastRule() const { return LastRule; }

  void setLastRule(RuleContainer *R) { LastRule = R; }

  RuleContainer *createDefaultRule(Module &M);

  // ------------------Branch island support ------------------------
  BranchIslandsRange getBranchIslands() {
    return llvm::make_range(BranchIslands.begin(), BranchIslands.end());
  }

  void addBranchIsland(BranchIsland *B) { BranchIslands.push_back(B); }

  void addBranchIsland(ResolveInfo *Symbol, BranchIsland *B) {
    BranchIslandForSymbol[Symbol];
    BranchIslandForSymbol[Symbol].push_back(B);
    BranchIslands.push_back(B);
  }

  uint32_t getNumBranchIslands() const { return BranchIslands.size(); }

  void dump(llvm::raw_ostream &Outs) const;

  uint64_t getHash() {
    if (!Hash)
      computeHash();
    return Hash;
  }

  uint64_t getPAddr() const { return PhysicalAddress; }
  void setPaddr(uint64_t A) { PhysicalAddress = A; }

  bool hasOverlayDesc() const { return ThisOverlayDesc != nullptr; }

  OverlayDesc *getOverlayDesc() const { return ThisOverlayDesc; }

  void setOverlayDesc(OverlayDesc *O) { ThisOverlayDesc = O; }

  const OutputSectDesc *getOutputSectDesc() const { return OutputSectionDesc; }

  // ----------------------Reuse trampolines optimization---------------
  std::vector<BranchIsland *>
  getBranchIslandsForSymbol(ResolveInfo *Symbol) const {
    std::vector<BranchIsland *> Islands;
    auto Iter = BranchIslandForSymbol.find(Symbol);
    if (Iter == BranchIslandForSymbol.end())
      return Islands;
    return Iter->second;
  }

  // -------------------- Add Linker script rules ------------------------
  RuleContainer *createRule(eld::Module &M, std::string Annotation,
                            InputFile *I);

  bool insertAfterRule(RuleContainer *I, RuleContainer *R);

  bool insertBeforeRule(RuleContainer *I, RuleContainer *R);

  // -------------------- String merging support -------------------------

  MergeableString *getMergedString(const MergeableString *S) const {
    auto Str = UniqueStrings.find(S->String);
    if (Str == UniqueStrings.end())
      return nullptr;
    MergeableString *MergedString = Str->second;
    if (MergedString == S)
      return nullptr;
    return MergedString;
  }

  void addString(MergeableString *S) {
    AllStrings.push_back(S);
    UniqueStrings.insert({S->String, S});
  }

  uint64_t getTrampolineCount(const std::string &TrampolineName);

  uint64_t getTotalTrampolineCount() const;

  // Update epilog in OutputSectionEntry to point epilog entries to
  // entries created in the linker
  eld::Expected<void> updateEpilog(Module &M);

  const llvm::SmallVectorImpl<MergeableString *> &getMergeStrings() const {
    return AllStrings;
  }

  // -------------------- Constant merging support ------------------------

  MergeableConstant *findConstant(const MergeableConstant *C) const {
    auto Const = UniqueConstants.find(C->Data);
    if (Const == UniqueConstants.end())
      return nullptr;
    for (MergeableConstant *MergedConstant : Const->second) {
      if (MergedConstant != C && !MergedConstant->Exclude &&
          MergedConstant->isAlignmentCompatible(*C))
        return MergedConstant;
    }
    return nullptr;
  }

  MergeableConstant *getMergedConstant(const MergeableConstant *C) const {
    MergeableConstant *MergedConstant = findConstant(C);
    if (!MergedConstant)
      return nullptr;
    // Merge only when both input offsets can satisfy their section-alignment
    // constraints at the same output address.
    if (MergedConstant->getAlignment() < C->getAlignment())
      return nullptr;
    return MergedConstant;
  }

  void addConstant(MergeableConstant *C, bool RecordForMap) {
    if (RecordForMap)
      AllConstants.push_back(C);
    if (!C->Exclude)
      UniqueConstants[C->Data].push_back(C);
  }

  const llvm::SmallVectorImpl<MergeableConstant *> &getMergeConstants() const {
    return AllConstants;
  }

private:
  std::string Name;
  OutputSectDesc *OutputSectionDesc = nullptr;
  ELFSection *OutputELFSection = nullptr;
  ELFSegment *LoadSegment = nullptr;
  size_t Order = UINT_MAX;
  bool IsDiscard;
  InputList Inputs;
  SymbolAssignments PostOutputSectionAssignments;
  RuleContainer *FirstNonEmptyRule = nullptr;
  RuleContainer *LastRule = nullptr;
  std::vector<BranchIsland *> BranchIslands;
  std::unordered_map<ResolveInfo *, std::vector<BranchIsland *>>
      BranchIslandForSymbol;
  llvm::StringMap<MergeableString *> UniqueStrings;
  llvm::SmallVector<MergeableString *, 0> AllStrings;
  llvm::StringMap<llvm::SmallVector<MergeableConstant *, 1>> UniqueConstants;
  llvm::SmallVector<MergeableConstant *, 0> AllConstants;
  uint64_t Hash = 0;
  llvm::StringMap<uint64_t> TrampolineNameToCountMap;
  uint64_t PhysicalAddress = 0;
  OverlayDesc *ThisOverlayDesc = nullptr;
};

} // namespace eld

#endif
