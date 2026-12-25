//===- HexagonTLSStub.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "HexagonTLSStub.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include <string>

using namespace eld;

HexagonTLSStub::HexagonTLSStub(StubType T, ELFSection *O, ResolveInfo *R,
                               uint32_t Align, uint32_t size)
    : TargetFragment(TargetFragment::TargetSpecific, O, R, Align, size),
      TLSStubKind(T) {
  if (O)
    O->addFragmentAndUpdateSize(this);
}

HexagonTLSStub *HexagonGDStub::Create(Module &LinkModule,
                                      const LinkerConfig &Config,
                                      ELFSection *O) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::string name = HexagonTLSStub::stubName(HexagonTLSStub::GD).str();
  LDSymbol *symbol = LinkModule.getIRBuilder()
                         ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                             O->getInputFile(), name, ResolveInfo::Function,
                             ResolveInfo::Undefined, ResolveInfo::Global,
                             0, // size
                             0, // value
                             FragmentRef::null(), ResolveInfo::Default,
                             true /* isPostLTOPhase */);
  if (Config.getOptions().isSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(name))
    DiagEngine->raise(Diag::target_specific_symbol) << name;
  // GC is already complete, mark this stub as it is needed
  symbol->setShouldIgnore(false);
  HexagonTLSStub *T = make<HexagonGDStub>(O, symbol->getResolveInfo());
  return T;
}

HexagonTLSStub *HexagonGDIEStub::Create(Module &LinkModule,
                                        const LinkerConfig &Config,
                                        ELFSection *O) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  HexagonTLSStub *T = make<HexagonGDIEStub>(O, nullptr);
  LDSymbol *symbol =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              O->getInputFile(), T->name(), ResolveInfo::Function,
              ResolveInfo::Define, ResolveInfo::Global,
              T->getSize(), // size
              0,            // value
              make<FragmentRef>(*T, 0), ResolveInfo::Default,
              true /* isPostLTOPhase */);
  if (Config.getOptions().isSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(T->name()))
    DiagEngine->raise(Diag::target_specific_symbol) << T->name();
  // GC is already complete, mark this stub as it is needed
  symbol->setShouldIgnore(false);
  symbol->getResolveInfo()->setResolvedOrigin(O->getInputFile());
  T->setSymInfo(symbol->getResolveInfo());
  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  if (layoutInfo) {
    layoutInfo->recordFragment(O->getInputFile(), O, T);
    layoutInfo->recordSymbol(T, symbol);
  }
  return T;
}

HexagonTLSStub *HexagonLDLEStub::Create(Module &LinkModule,
                                        const LinkerConfig &Config,
                                        ELFSection *O) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  HexagonTLSStub *T = make<HexagonLDLEStub>(O, nullptr);
  LDSymbol *symbol =
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              O->getInputFile(), T->name(), ResolveInfo::Function,
              ResolveInfo::Define, ResolveInfo::Global,
              T->getSize(), // size
              0,            // value
              make<FragmentRef>(*T, 0), ResolveInfo::Default,
              true /* isPostLTOPhase */);
  symbol->getResolveInfo()->setResolvedOrigin(O->getInputFile());
  if (Config.getOptions().isSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(T->name()))
    DiagEngine->raise(Diag::target_specific_symbol) << T->name();
  // GC is already complete, mark this stub as it is needed
  symbol->setShouldIgnore(false);
  T->setSymInfo(symbol->getResolveInfo());
  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  if (layoutInfo) {
    layoutInfo->recordFragment(O->getInputFile(), O, T);
    layoutInfo->recordSymbol(T, symbol);
  }
  return T;
}
