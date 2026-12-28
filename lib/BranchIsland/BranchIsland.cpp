//===- BranchIsland.cpp----------------------------------------------------===//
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
#include "eld/BranchIsland/BranchIsland.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/Stub.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/ResolveInfo.h"

using namespace eld;

//==========================
// BranchIsland

BranchIsland::BranchIsland(Stub *TargetStub) : IslandStub(TargetStub) {}

BranchIsland::~BranchIsland() = default;

int64_t BranchIsland::branchIslandAddr(Module &LinkModule,
                                       const LinkerConfig &Config) {
  ResolveInfo *BranchIslandInfo = getSymInfo();
  if (BranchIslandInfo->getOutputSymbol()->hasFragRef()) {
    const FragmentRef *FragRef =
        BranchIslandInfo->getOutputSymbol()->getFragRef();
    return FragRef->getOutputELFSection()->getAddr() +
           FragRef->getOutputOffset(LinkModule, Config);
  }
  return BranchIslandInfo->getOutputSymbol()->getValue();
}

ResolveInfo *BranchIsland::getSymInfo() const {
  return getStub()->getSymInfo();
}
