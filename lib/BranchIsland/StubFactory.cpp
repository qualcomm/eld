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
StubFactory::StubFactory(Stub *TargetStub) { Stubs.emplace_back(TargetStub); }

StubFactory::StubFactory() {}

StubFactory::~StubFactory() {}

void StubFactory::registerStub(Stub *PStub) { Stubs.emplace_back(PStub); }

/// create - create a stub if needed, otherwise return nullptr
std::pair<BranchIsland *, bool>
StubFactory::create(Relocation &PReloc, eld::IRBuilder &PBuilder,
                    BranchIslandFactory &PBrIslandFactory,
                    GNULDBackend &PBackend, const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  // If the target has not registered a stub to check relocations
  // against, we cannot create a stub.
  if (Stubs.empty()) {
    assert(0 && "target is calling relaxation without a stub registered");
    return std::make_pair(nullptr, false);
  }

  int64_t TargetSymbolValue = 0;

  LDSymbol *Symbol = PReloc.symInfo()->outSymbol();
  if (Symbol->hasFragRef()) {
    uint64_t Value =
        Symbol->fragRef()->getOutputOffset(PBuilder.getModule(), Config);
    uint64_t Addr = Symbol->fragRef()->getOutputELFSection()->addr();
    TargetSymbolValue = Addr + Value;
  } else
    TargetSymbolValue = Symbol->value();

  Stub *Stub = PBackend.getBranchIslandStub(&PReloc, TargetSymbolValue);

  if (!Stub)
    return std::make_pair(nullptr, false);

  // Check the range to the address that the relocation actually targets.
  if (Stub->shouldUsePLTAddrForRangeCheck() && PReloc.shouldUsePLTAddr())
    TargetSymbolValue = PBackend.getPLTAddr(PReloc.symInfo());

  int64_t Offset = 0;
  if (!Stub->isNeeded(&PReloc, TargetSymbolValue, PBuilder.getModule(),
                      Config) &&
      Stub->isRelocInRange(&PReloc, TargetSymbolValue, Offset,
                           PBuilder.getModule(), Config))
    return std::make_pair(nullptr, false);

  std::pair<BranchIsland *, bool> BranchIsland =
      PBrIslandFactory.createBranchIsland(PReloc, Stub, PBuilder,
                                          PBackend.getRelocator());

  if (BranchIsland.first) {
    if (PBuilder.getModule().getPrinter()->traceTrampolines()) {
      std::lock_guard<std::mutex> Guard(Mutex);
      DiagEngine->raise(Diag::trampoline_symbol) << PReloc.getSymbolName(
          PReloc.symInfo(), Config.getOptions().shouldDemangle());
      llvm::outs() << " ";
      if (BranchIsland.second) {
        DiagEngine->raise(Diag::reuse_stub)
            << PReloc.getSymbolName(BranchIsland.first->symInfo(),
                                    Config.getOptions().shouldDemangle());
      } else {
        DiagEngine->raise(Diag::create_stub)
            << PReloc.getSymbolName(BranchIsland.first->symInfo(),
                                    Config.getOptions().shouldDemangle());
      }
      DiagEngine->raise(Diag::set_call_from_stub)
          << PReloc.getFragmentPath(nullptr, PReloc.targetRef()->frag(),
                                    Config.getOptions())
          << PReloc.getSymbolName(BranchIsland.first->symInfo(),
                                  Config.getOptions().shouldDemangle());
      DiagEngine->raise(Diag::destination_stub) << llvm::utohexstr(
          PReloc.place(PBuilder.getModule(), Config), /*LowerCase*/ true);
    }
    PReloc.setSymInfo(BranchIsland.first->symInfo());
    return BranchIsland;
  }

  return std::make_pair(nullptr, false);
}
