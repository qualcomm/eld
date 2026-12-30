//===- StubFactory.cpp-----------------------------------------------------===//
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
#include "eld/BranchIsland/StubFactory.h"
#include "eld/BranchIsland/BranchIsland.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Fragment/Stub.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/Relocator.h"
#include <string>

using namespace eld;
//===----------------------------------------------------------------------===//
// StubFactory
//===----------------------------------------------------------------------===//
StubFactory::StubFactory(Stub &TargetStub) : Stubs{&TargetStub} {}

StubFactory::StubFactory() = default;

StubFactory::~StubFactory() = default;

void StubFactory::registerStub(Stub &TargetStub) {
  Stubs.emplace_back(&TargetStub);
}

/// create - create a stub if needed, otherwise return nullptr
std::pair<BranchIsland *, bool>
StubFactory::create(Relocation &BranchReloc, eld::IRBuilder &Builder,
                    BranchIslandFactory &IslandFactory, GNULDBackend &Backend,
                    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  // If the target has not registered a stub to check relocations
  // against, we cannot create a stub.
  if (Stubs.empty()) {
    assert(0 && "target is calling relaxation without a stub registered");
    return std::make_pair(nullptr, false);
  }

  int64_t TargetSymbolValue = 0;

  LDSymbol *Symbol = BranchReloc.getSymInfo()->getOutputSymbol();
  if (Symbol->hasFragRef()) {
    uint64_t Value =
        Symbol->getFragRef()->getOutputOffset(Builder.getModule(), Config);
    uint64_t Addr = Symbol->getFragRef()->getOutputELFSection()->getAddr();
    TargetSymbolValue = Addr + Value;
  } else
    TargetSymbolValue = Symbol->getValue();

  Stub *Stub = Backend.getBranchIslandStub(&BranchReloc, TargetSymbolValue);

  if (!Stub)
    return std::make_pair(nullptr, false);

  // Check the range to the address that the relocation actually targets.
  if (Stub->shouldUsePLTAddrForRangeCheck() && BranchReloc.shouldUsePLTAddr())
    TargetSymbolValue = Backend.getPLTAddr(BranchReloc.getSymInfo());

  int64_t Offset = 0;
  if (!Stub->isNeeded(&BranchReloc, TargetSymbolValue, Builder.getModule(),
                      Config) &&
      Stub->isRelocInRange(&BranchReloc, TargetSymbolValue, Offset,
                           Builder.getModule(), Config))
    return std::make_pair(nullptr, false);

  std::pair<BranchIsland *, bool> BranchIsland =
      IslandFactory.createBranchIsland(BranchReloc, *Stub, Builder,
                                       Backend.getRelocator());

  if (BranchIsland.first) {
    if (Builder.getModule().getPrinter()->traceTrampolines()) {
      std::lock_guard<std::mutex> Guard(Mutex);
      DiagEngine->raise(Diag::trampoline_symbol) << BranchReloc.getSymbolName(
          BranchReloc.getSymInfo(), Config.getOptions().shouldDemangle());
      llvm::outs() << " ";
      if (BranchIsland.second) {
        DiagEngine->raise(Diag::reuse_stub)
            << BranchReloc.getSymbolName(BranchIsland.first->getSymInfo(),
                                         Config.getOptions().shouldDemangle());
      } else {
        DiagEngine->raise(Diag::create_stub)
            << BranchReloc.getSymbolName(BranchIsland.first->getSymInfo(),
                                         Config.getOptions().shouldDemangle());
      }
      DiagEngine->raise(Diag::set_call_from_stub)
          << BranchReloc.getFragmentPath(
                 nullptr, BranchReloc.getTargetRef()->getFragment(),
                 Config.getOptions())
          << BranchReloc.getSymbolName(BranchIsland.first->getSymInfo(),
                                       Config.getOptions().shouldDemangle());
      DiagEngine->raise(Diag::destination_stub) << llvm::utohexstr(
          BranchReloc.place(Builder.getModule(), Config), /*LowerCase*/ true);
    }
    BranchReloc.setSymInfo(BranchIsland.first->getSymInfo());
    return BranchIsland;
  }

  return std::make_pair(nullptr, false);
}
