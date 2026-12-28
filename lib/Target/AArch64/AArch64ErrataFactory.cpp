//===- AArch64ErrataFactory.cpp--------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "AArch64ErrataFactory.h"
#include "AArch64ErrataIslandFactory.h"
#include "eld/BranchIsland/BranchIsland.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Fragment/Stub.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include <string>

using namespace eld;

//===----------------------------------------------------------------------===//
// AArch64ErrataFactory
//===----------------------------------------------------------------------===//
AArch64ErrataFactory::AArch64ErrataFactory(Stub *TargetStub)
    : ErrataStub(TargetStub) {}

AArch64ErrataFactory::~AArch64ErrataFactory() = default;

/// create - create a stub if needed, otherwise return nullptr
BranchIsland *
AArch64ErrataFactory::create(Fragment *Frag, uint32_t Offset,
                             eld::IRBuilder &Builder,
                             AArch64ErrataIslandFactory &IslandFactory) {
  // If the target has not registered a stub to check relocations
  // against, we cannot create a stub.
  Stub *TargetStub = getTargetStub();
  if (!TargetStub) {
    assert(0 && "target is calling relaxation without a stub registered");
    return nullptr;
  }

  BranchIsland *ErrataIsland = IslandFactory.createAArch64ErrataIsland(
      Frag, Offset, TargetStub, Builder);

  if (ErrataIsland) {
    return ErrataIsland;
  } else {
    assert(0 && "cannot create errata island");
  }

  return nullptr;
}
