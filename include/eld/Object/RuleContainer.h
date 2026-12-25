//===- RuleContainer.h-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_OBJECT_RULECONTAINER_H
#define ELD_OBJECT_RULECONTAINER_H

#include "eld/Object/LinkerSectionKind.h"
#include "eld/Object/SectionMap.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/InputSectDesc.h"
#include "eld/Script/OutputSectDesc.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/Support/DataTypes.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace eld {

class ELFSection;
class LinkerScript;
class EhFrameHdrSection;
class OutputSectionEntry;
class SectionMap;

class RuleContainer {
public:
  typedef std::vector<Assignment *> SymbolAssignments;
  using SymbolAssignmentsRange =
      llvm::iterator_range<SymbolAssignments::iterator>;

  RuleContainer(
      SectionMap *Parent, std::string SectionName,
      InputSectDesc::Policy MatchPolicy,
      WildcardPattern::SortPolicy SortPolicy = WildcardPattern::SORT_NONE);

  RuleContainer(SectionMap *Parent, const InputSectDesc &InputDesc);

  InputSectDesc::Policy getMatchPolicy() const { return MatchPolicy; }

  const InputSectDesc::Spec &getMatchSpec() const { return MatchSpec; }

  const ELFSection *getSection() const { return RuleSection; }
  ELFSection *getSection() { return RuleSection; }

  std::vector<ELFSection *> &getMatchedInputSections() {
    return MatchedInputSections;
  }

  const std::vector<ELFSection *> &getMatchedInputSections() const {
    return MatchedInputSections;
  }

  void addMatchedSection(ELFSection *Section) {
    MatchedInputSections.push_back(Section);
  }

  void clearSections() { MatchedInputSections.clear(); }

  void clearFragments();

  void setRuleHash(uint64_t RHash) { RuleHash = RHash; }

  std::optional<uint64_t> getRuleHash() const { return RuleHash; }

  void init(ELFSection *SourceSection);

  SymbolAssignmentsRange getSymbolAssignmentsRange() {
    auto &SymbolList = getSymbolAssignments();
    return llvm::make_range(SymbolList.begin(), SymbolList.end());
  }

  const SymbolAssignments &getSymbolAssignments() const { return Assignments; }
  SymbolAssignments &getSymbolAssignments() { return Assignments; }

  void setFragment(Fragment *Frag) { RuleFragment = Frag; }

  Fragment *getFragment() const { return RuleFragment; }

  const InputSectDesc *getInputDesc() const { return InputDesc; }

  bool isEntry() const {
    return getMatchPolicy() == InputSectDesc::Keep ||
           getMatchPolicy() == InputSectDesc::SpecialKeep ||
           getMatchPolicy() == InputSectDesc::KeepFixed;
  }

  bool isSpecial() const {
    return getMatchPolicy() == InputSectDesc::SpecialKeep ||
           getMatchPolicy() == InputSectDesc::SpecialNoKeep;
  }

  bool isFixed() const {
    return getMatchPolicy() == InputSectDesc::Fixed ||
           getMatchPolicy() == InputSectDesc::KeepFixed;
  }

  int getMatchCount() const { return MatchCount; }
  void incMatchCount() { ++MatchCount; }

  std::chrono::system_clock::duration const &getMatchTime() const {
    return MatchTime;
  }

  void addMatchTime(std::chrono::system_clock::duration const &Inc) {
    std::lock_guard<std::mutex> MatchTimeGuard(MatchTimeMutex);
    MatchTime += Inc;
  }

  // Does this rule container have any fragments?
  bool hasContent() const;

  // Get the first fragment contained in this rule
  Fragment *getFirstFrag() const;

  // Get the last fragment contained in this rule
  Fragment *getLastFrag() const;

  bool hasAssignments() const { return !getSymbolAssignments().empty(); }

  bool isDirty() const { return Dirty; }

  void setDirty() { Dirty = true; }

  void setNextRule(RuleContainer *Rule) { NextRule = Rule; }

  RuleContainer *getNextRule() const { return NextRule; }

  RuleContainer *getNextRuleWithContent() const;

  void dumpMap(llvm::raw_ostream &OS);

  /// Updates matched sections property of all the rules.
  static void updateMatchedSections(const Module &Module);

  /// Get rule container as a string for diagnostics.
  std::string getAsString() const;

private:
  std::optional<uint64_t> RuleHash;
  InputSectDesc::Policy MatchPolicy;
  InputSectDesc::Spec MatchSpec;
  ELFSection *RuleSection = nullptr;
  std::vector<ELFSection *> MatchedInputSections;
  SymbolAssignments Assignments;
  bool Dirty = false;
  Fragment *RuleFragment = nullptr;
  const InputSectDesc *InputDesc = nullptr;
  std::atomic<uint32_t> MatchCount{0};
  std::chrono::system_clock::duration MatchTime{0};
  std::mutex MatchTimeMutex;
  RuleContainer *NextRule = nullptr;
};

} // end namespace eld

#endif
