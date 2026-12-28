//===- BranchIsland.h------------------------------------------------------===//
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
#ifndef ELD_BRANCHISLAND_BRANCHISLAND_H
#define ELD_BRANCHISLAND_BRANCHISLAND_H

#include "eld/Fragment/Stub.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/Support/DataTypes.h"
#include <set>
#include <string>

namespace eld {

class LinkerConfig;
class Module;
class Stub;
class ELFSection;
class Relocation;

/** \class BranchIsland
 *  \brief BranchIsland is a collection of stubs
 *
 */
class BranchIsland {
public:
  typedef std::vector<Relocation *> RelocationListType;
  using RelocationRange = llvm::iterator_range<RelocationListType::iterator>;

public:
  BranchIsland(Stub *TargetStub);

  ~BranchIsland();

  /// relocation iterator range of the island
  RelocationRange getRelocations() {
    return llvm::make_range(Relocations.begin(), Relocations.end());
  }

  bool canReuseBranchIsland(const ResolveInfo *SymbolInfo, int64_t RelocAddend,
                            bool UseAddends, Stub &CandidateStub) const {
    if (getStub() && !getStub()->isCompatible(&CandidateStub))
      return false;
    const ResolveInfo *SavedInfo = getStub()->getSavedSymInfo();
    // For local symbols, the filename should also match.
    if (SymbolInfo->getType() == ResolveInfo::Section ||
        SymbolInfo->getBinding() == ResolveInfo::Local) {
      if (SavedInfo &&
          SymbolInfo->getResolvedOrigin() != SavedInfo->getResolvedOrigin())
        return false;
    }
    if (!SavedInfo || SavedInfo->getNameData() != SymbolInfo->getNameData())
      return false;
    return !UseAddends || RelocAddend == Addend;
  }

  /// addRelocation - add a relocation into island
  void addRelocation(Relocation &Reloc) { Relocations.push_back(&Reloc); }

  /// save relocation.
  bool saveTrampolineInfo(Relocation &Reloc, int64_t RelocAddend) {
    OriginalRelocation = &Reloc;
    Addend = RelocAddend;
    return true;
  }

  int64_t branchIslandAddr(Module &LinkModule, const LinkerConfig &Config);

  ResolveInfo *getSymInfo() const;

  Stub *getStub() const { return IslandStub; }

  eld::Relocation *getOrigRelocation() const { return OriginalRelocation; }

  uint64_t getAddend() const { return Addend; }

  void addReuse(Relocation *Reloc) { ReusedBy.insert(Reloc); }

  const std::set<Relocation *> &getReuses() const { return ReusedBy; }

private:
  Stub *IslandStub;
  eld::Relocation *OriginalRelocation = nullptr;
  int64_t Addend = 0;
  RelocationListType Relocations;
  std::set<Relocation *> ReusedBy;
};

} // namespace eld

#endif
