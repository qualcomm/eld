//===- BranchIslandFactory.h-----------------------------------------------===//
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
#ifndef ELD_BRANCHISLAND_BRANCHISLANDFACTORY_H
#define ELD_BRANCHISLAND_BRANCHISLANDFACTORY_H

#include "eld/BranchIsland/BranchIsland.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include <mutex>

namespace eld {

class LinkerConfig;
class Fragment;
class Module;
class LDSymbol;
class FragmentRef;

/** \class BranchIslandFactory
 *  \brief
 *
 */
class BranchIslandFactory {
public:
  BranchIslandFactory(bool MatchAddends, LinkerConfig &LinkConfig);

  ~BranchIslandFactory();

  // Create a branch island.
  std::pair<BranchIsland *, bool>
  createBranchIsland(Relocation &BranchReloc, Stub &TargetStub,
                     eld::IRBuilder &Builder, const Relocator *TargetRelocator);

private:
  BranchIsland *findBranchIsland(Module &LinkModule, Relocation &BranchReloc,
                                 Stub &TargetStub, int64_t Addend);

  LDSymbol *createSymbol(Module &LinkModule, InputFile *Input,
                         const std::string &Name, ResolveInfo::SizeType Size,
                         LDSymbol::ValueType Value, FragmentRef *TargetRef);

  bool shouldMatchAddends() const { return MatchAddends; }

  int64_t BranchIslandCount = 0;
  int64_t CloneCount = 0;
  bool MatchAddends;
  std::mutex Mutex;
  LinkerConfig &Config;
};

} // namespace eld

#endif
