//===- NamePool.cpp--------------------------------------------------------===//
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

#include "eld/SymbolResolver/NamePool.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Input/InputFile.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Plugin/PluginManager.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/StaticResolver.h"
#include "eld/SymbolResolver/SymbolInfo.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// NamePool
//===----------------------------------------------------------------------===//
NamePool::NamePool(eld::LinkerConfig &LinkConfig, PluginManager &Pm)
    : Config(LinkConfig), SymbolResolver(make<StaticResolver>()),
      IsSymbolTracingRequested(Config.getOptions().isSymbolTracingRequested()),
      PM(Pm) {}

NamePool::~NamePool() = default;

/// createSymbol - create a symbol
ResolveInfo *NamePool::createSymbol(
    InputFile *Input, std::string SymbolName, bool IsSymbolInDynamicLibrary,
    ResolveInfo::Type Type, ResolveInfo::Desc Desc,
    ResolveInfo::Binding Binding, ResolveInfo::SizeType Size,
    ResolveInfo::Visibility Visibility, bool IsPostLtoPhase) {
  llvm::StringRef SymName = Saver.save(SymbolName);
  // FIXME: Why not pass all the values in the constructor itself?
  // Passing values in the constructor will ensure that the caller
  // does not miss setting any important property.
  ResolveInfo *Info = make<ResolveInfo>(SymName);
  Info->setIsSymbol(true);
  Info->setSource(IsSymbolInDynamicLibrary);
  Info->setType(Type);
  Info->setDesc(Desc);
  Info->setBinding(Binding);
  Info->setVisibility(Visibility);
  Info->setSize(Size);
  if (Input)
    Info->setResolvedOrigin(Input);
  if (Binding != ResolveInfo::Local)
    return Info;
  if (getSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(SymbolName)) {
    std::string InputPath =
        Input ? Input->getInput()->decoratedPath() : "(Not applicable)";
    Config.raise(Diag::add_new_symbol)
        << SymbolName << InputPath << Info->infoAsString();
  }
  LocalSymbols.push_back(Info);
  return Info;
}

ResolveInfo *NamePool::insertLocalSymbol(ResolveInfo InputSymbolResolveInfo,
                                         const LDSymbol &Sym) {
  ASSERT(InputSymbolResolveInfo.isLocal(), "Invalid symbol binding!");
  ResolveInfo *RI = make<ResolveInfo>(InputSymbolResolveInfo);
  InputFile *IF = InputSymbolResolveInfo.resolvedOrigin();
  if (getSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(Sym, InputSymbolResolveInfo)) {
    std::string InputPath =
        IF ? IF->getInput()->decoratedPath() : "(Not applicable)";
    Config.raise(Diag::add_new_symbol)
        << getDecoratedName(Sym, InputSymbolResolveInfo) << InputPath
        << RI->infoAsString();
  }
  LocalSymbols.push_back(RI);
  return RI;
}

/// Performs symbol resolution for the specified symbol.
///
/// All the symbols with the same name share the same ResolveInfo
/// object. If there are 2 symbols with the same name: inputSym1 and
/// inputSym2, and inputSym2 overrides inputSym1 then ResolveInfo object
/// will be modified to reflect the override. ResolveInfo stores the output
/// symbol properties.
///
/// This function sets/overrides all the output symbol properties stored in
/// the ResolveInfo object, except symbol value.
///
/// @returns true if symbol resolution is successful; Otherwise returns false.
/// Symbol resolution fails if the previous symbol and the new symbol are not
/// compatible.
/// @param Resolution Receives the resolved symbol and its status.
bool NamePool::insertSymbol(
    InputFile *Input, std::string SymbolName, bool IsSymbolInDynamicLibrary,
    ResolveInfo::Type Type, ResolveInfo::Desc Desc,
    ResolveInfo::Binding Binding, ResolveInfo::SizeType Size,
    LDSymbol::ValueType Value, ResolveInfo::Visibility Visibility,
    ResolveInfo *PreviousInfo, Resolver::Result &Resolution,
    bool IsPostLtoPhase, bool IsBitCode, unsigned int SymbolIndex,
    DiagnosticPrinter *Printer) {
  bool Exist = false;
  ResolveInfo *NewSymbol = nullptr;
  ResolveInfo *ExistingSymbol = nullptr;
  auto I = GlobalSymbols.find(SymbolName);

  // Setup the New symbol.
  llvm::StringRef SymName = Saver.save(SymbolName);
  NewSymbol = make<ResolveInfo>(SymName);

  if (I == GlobalSymbols.end()) {
    GlobalSymbols[SymbolName] = NewSymbol;
  } else {
    ExistingSymbol = I->getValue();
    Exist = true;
  }

  NewSymbol->setIsSymbol(true);
  NewSymbol->setSource(IsSymbolInDynamicLibrary);
  NewSymbol->setType(Type);
  NewSymbol->setDesc(Desc);
  NewSymbol->setBinding(Binding);
  NewSymbol->setVisibility(Visibility);
  NewSymbol->setSize(Size);
  if (Input)
    NewSymbol->setResolvedOrigin(Input);
  if (IsBitCode)
    NewSymbol->setInBitCode(IsBitCode);

  SymbolInfo SymInfo(SymName, Input, Size, Binding, Type, Visibility, Desc,
                     IsBitCode);
  // We do not create input symbols for non object file symbols!
  DiagnosticPrinter *DP = Config.getPrinter();
  auto OldErrorCount = DP->getNumErrors() + DP->getNumFatalErrors();
  PM.callVisitSymbolHook(/*sym=*/nullptr, SymName, SymInfo);
  auto NewErrorCount = DP->getNumErrors() + DP->getNumFatalErrors();
  if (NewErrorCount != OldErrorCount)
    return false;

  bool Traceme = false;

  if (getSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(SymbolName)) {
    Traceme = true;
    std::string InputPath =
        Input ? Input->getInput()->decoratedPath() : "(Not applicable)";
    Config.raise(Diag::add_new_symbol)
        << SymbolName << InputPath << NewSymbol->infoAsString();
  }

  if (!Exist) {
    // ExistingSymbol is neither existed nor a symbol.
    Resolution.Info = NewSymbol;
    Resolution.Existent = false;
    Resolution.Overriden = true;
    return true;
  }
  if (nullptr != PreviousInfo) {
    // existent, remember its attribute
    PreviousInfo->override(*ExistingSymbol);
  }

  if (!canSymbolsBeResolved(ExistingSymbol, NewSymbol))
    return false;

  // exist and is a symbol
  // symbol resolution
  bool Override = false;

  bool OverrideByLto =
      IsPostLtoPhase && ExistingSymbol->isBitCode() && !NewSymbol->isBitCode();
  if (IsPostLtoPhase && !ExistingSymbol->isBitCode() &&
      !NewSymbol->isBitCode() && !ExistingSymbol->isUndef() &&
      !ExistingSymbol->isDyn() && !ExistingSymbol->isCommon() &&
      ExistingSymbol->outSymbol()) {
    if (ExistingSymbol->outSymbol()->hasFragRef() && ExistingSymbol->outSymbol()
                                                         ->fragRef()
                                                         ->frag()
                                                         ->getOwningSection()
                                                         ->isIgnore())
      OverrideByLto = true;
  }
  if (OverrideByLto) {

    ExistingSymbol->override(*NewSymbol, false);
    ExistingSymbol->setSize(NewSymbol->size());
    ExistingSymbol->overrideAttributes(*NewSymbol);
    ExistingSymbol->overrideVisibility(*NewSymbol);
    ExistingSymbol->setBinding(NewSymbol->binding());
    ExistingSymbol->setInBitCode(NewSymbol->isBitCode());

    Resolution.Info = ExistingSymbol;
    Resolution.Existent = true;
    Resolution.Overriden = true;
  } else if (SymbolResolver->resolve(*ExistingSymbol, *NewSymbol, Override,
                                     Value, &Config, IsPostLtoPhase)) {
    Resolution.Info = ExistingSymbol;
    Resolution.Existent = true;
    Resolution.Overriden = Override;
    if (PreviousInfo)
      Resolution.Info->setReserved(PreviousInfo->reserved());
  } else {
    return false;
  }

  if (Traceme) {
    InputFile *ResolvedOrigin = ExistingSymbol->resolvedOrigin();
    std::string InputPath = ResolvedOrigin
                                ? ResolvedOrigin->getInput()->decoratedPath()
                                : "(Not applicable)";
    Config.raise(Diag::resolve_new_symbol)
        << SymbolName << InputPath << ExistingSymbol->infoAsString();
  }
  return true;
}

bool NamePool::getSymbolTracingRequested() const {
  return IsSymbolTracingRequested;
}

bool NamePool::resolvePair(ResolveInfo &OldRI, ResolveInfo &NewRI,
                           bool IsPostLtoPhase) {
  bool Override = false;
  LDSymbol::ValueType Value =
      NewRI.outSymbol() ? NewRI.outSymbol()->value() : NewRI.value();
  SymbolResolver->resolve(OldRI, NewRI, Override, Value, &Config,
                          IsPostLtoPhase);
  return Override;
}
/// findInfo - find the resolved ResolveInfo
ResolveInfo *NamePool::findInfo(const std::string &symbolName) {
  auto entry = GlobalSymbols.find(symbolName);
  if (entry == GlobalSymbols.end())
    return nullptr;
  return entry->getValue();
}

/// findInfo - find the resolved ResolveInfo
const ResolveInfo *NamePool::findInfo(const std::string &symbolName) const {
  auto entry = GlobalSymbols.find(symbolName);
  if (entry == GlobalSymbols.end())
    return nullptr;
  return entry->getValue();
}

/// findSymbol - find the resolved output LDSymbol
LDSymbol *NamePool::findSymbol(const std::string &symbolName) {
  ResolveInfo *info = findInfo(symbolName);
  if (nullptr == info)
    return nullptr;
  return info->outSymbol();
}

/// findSymbol - find the resolved output LDSymbol
const LDSymbol *NamePool::findSymbol(const std::string &symbolName) const {
  const ResolveInfo *info = findInfo(symbolName);
  if (nullptr == info)
    return nullptr;
  return info->outSymbol();
}

void NamePool::setupNullSymbol() {
  // Setup Null LDSymbol.
  LDSymbol *NullSymbol = LDSymbol::null();
  if (!NullSymbol->resolveInfo()) {
    ResolveInfo::null()->setBinding(ResolveInfo::Local);
    ResolveInfo::null()->setOutSymbol(NullSymbol);
    NullSymbol->setResolveInfo(*ResolveInfo::null());
  }
}

/// createSymbol - create a symbol
LDSymbol *NamePool::createPluginSymbol(InputFile *Input, std::string SymbolName,
                                       Fragment *CurFragment, uint64_t Val) {
  llvm::StringRef SymName = Saver.save(SymbolName);
  ResolveInfo *Info = make<ResolveInfo>(SymName);
  Info->setIsSymbol(true);
  Info->setSource(false);
  Info->setType(ResolveInfo::NoType);
  Info->setDesc(ResolveInfo::Define);
  Info->setBinding(ResolveInfo::Local);
  Info->setVisibility(ResolveInfo::Default);
  Info->setSize(0);
  if (Input)
    Info->setResolvedOrigin(Input);
  LDSymbol *Sym = make<LDSymbol>(Info, false);
  if (Val > CurFragment->getOwningSection()->size())
    Val = CurFragment->getOwningSection()->size();
  Sym->setFragmentRef(make<FragmentRef>(*CurFragment, Val));
  Info->setOutSymbol(Sym);
  LocalSymbols.push_back(Info);
  return Sym;
}

std::string NamePool::getDecoratedName(const ResolveInfo *R,
                                       bool DoDeMangle) const {
  return R->getDecoratedName(DoDeMangle);
}

bool NamePool::checkTLSTypes(const ResolveInfo *Old,
                             const ResolveInfo *New) const {
  if (!(Old->isThreadLocal() || New->isThreadLocal()))
    return true;
  if (Old->type() == New->type())
    return true;

  std::string ErrMessage = Old->name();
  if (New->type() == ResolveInfo::ThreadLocal)
    ErrMessage += ": TLS ";
  else
    ErrMessage += ": non-TLS ";

  if (New->desc() != ResolveInfo::Undefined && !New->isCommon())
    ErrMessage += "definition in ";
  else
    ErrMessage += "reference in ";
  ErrMessage +=
      New->resolvedOrigin()->getInput()->decoratedPath(false) + " mismatches ";

  if (Old->type() == ResolveInfo::ThreadLocal)
    ErrMessage += "TLS ";
  else
    ErrMessage += "non-TLS ";

  if (Old->desc() != ResolveInfo::Undefined && !Old->isCommon())
    ErrMessage += "definition in ";
  else
    ErrMessage += "reference in ";
  ErrMessage += Old->resolvedOrigin()->getInput()->decoratedPath(false);
  Config.raise(Diag::tls_non_tls_symbol_mismatch) << ErrMessage;
  return false;
}

bool NamePool::canSymbolsBeResolved(const ResolveInfo *Old,
                                    const ResolveInfo *New) const {
  return checkTLSTypes(Old, New);
}

ResolveInfo NamePool::createInputSymbolRI(
    const std::string &SymName, InputFile &IF, bool IsDyn,
    ResolveInfo::Type SymType, ResolveInfo::Desc SymDesc,
    ResolveInfo::Binding SymBinding, ResolveInfo::SizeType SymSize,
    ResolveInfo::Visibility SymVisibility, LDSymbol::ValueType SymValue) const {
  llvm::StringRef SymNameRef = Saver.save(SymName);
  ResolveInfo RI(SymNameRef);
  RI.setIsSymbol(true);
  RI.setSource(IsDyn);
  RI.setType(SymType);
  RI.setDesc(SymDesc);
  RI.setBinding(SymBinding);
  RI.setVisibility(SymVisibility);
  RI.setSize(SymSize);
  RI.setResolvedOrigin(&IF);
  RI.setValue(SymValue, /*isFinal=*/false);
  RI.setInBitCode(IF.isBitcode());
  if (IsDyn && RI.canBePreemptible())
    RI.setExportToDyn();
  return RI;
}

bool NamePool::insertNonLocalSymbol(ResolveInfo InputSymbolResolveInfo,
                                    const LDSymbol &Sym, bool IsPostLtoPhase,
                                    Resolver::Result &Resolution) {
  bool Exist = false;
  llvm::StringRef SymName = InputSymbolResolveInfo.getName();
  auto I = GlobalSymbols.find(SymName);
  ResolveInfo *OldSymbol = nullptr;
  if (I == GlobalSymbols.end()) {
    GlobalSymbols[SymName] = make<ResolveInfo>(InputSymbolResolveInfo);
  } else {
    OldSymbol = I->getValue();
    Exist = true;
  }

  bool Traceme = false;
  if (getSymbolTracingRequested() &&
      Config.getOptions().traceSymbol(Sym, InputSymbolResolveInfo)) {
    Traceme = true;
    InputFile *IF = InputSymbolResolveInfo.resolvedOrigin();
    std::string InputPath =
        IF ? IF->getInput()->decoratedPath() : "(Not applicable)";
    Config.raise(Diag::add_new_symbol)
        << getDecoratedName(Sym, InputSymbolResolveInfo) << InputPath
        << InputSymbolResolveInfo.infoAsString();
  }

  if (!Exist) {
    Resolution.Info = GlobalSymbols[SymName];
    Resolution.Existent = false;
    Resolution.Overriden = true;
    return true;
  }

  if (!canSymbolsBeResolved(OldSymbol, &InputSymbolResolveInfo))
    return false;

  bool Override = false;

  bool OverrideByLto = IsPostLtoPhase && OldSymbol->isBitCode() &&
                       !InputSymbolResolveInfo.isBitCode();
  if (IsPostLtoPhase && !OldSymbol->isBitCode() &&
      !InputSymbolResolveInfo.isBitCode() && !OldSymbol->isUndef() &&
      !OldSymbol->isDyn() && !OldSymbol->isCommon() && OldSymbol->outSymbol()) {
    if (OldSymbol->outSymbol()->hasFragRef() && OldSymbol->outSymbol()
                                                    ->fragRef()
                                                    ->frag()
                                                    ->getOwningSection()
                                                    ->isIgnore())
      OverrideByLto = true;
  }

  if (OverrideByLto) {
    OldSymbol->override(InputSymbolResolveInfo, false);
    OldSymbol->setSize(InputSymbolResolveInfo.size());
    OldSymbol->overrideAttributes(InputSymbolResolveInfo);
    OldSymbol->overrideVisibility(InputSymbolResolveInfo);
    OldSymbol->setBinding(InputSymbolResolveInfo.binding());
    OldSymbol->setInBitCode(InputSymbolResolveInfo.isBitCode());

    Resolution.Info = OldSymbol;
    Resolution.Existent = true;
    Resolution.Overriden = true;
  } else if (SymbolResolver->resolve(*OldSymbol, InputSymbolResolveInfo,
                                     Override, InputSymbolResolveInfo.value(),
                                     &Config, IsPostLtoPhase)) {
    Resolution.Info = OldSymbol;
    Resolution.Existent = true;
    Resolution.Overriden = Override;
  } else {
    return false;
  }
  if (Traceme) {
    InputFile *ResolvedOrigin = OldSymbol->resolvedOrigin();
    std::string InputPath = ResolvedOrigin
                                ? ResolvedOrigin->getInput()->decoratedPath()
                                : "(Not applicable)";
    Config.raise(Diag::resolve_new_symbol)
        << getDecoratedName(Sym, InputSymbolResolveInfo) << InputPath
        << OldSymbol->infoAsString();
  }
  return true;
}

std::string NamePool::getDecoratedName(const LDSymbol &Sym,
                                       const ResolveInfo &RI) const {
  ResolveInfo Info(RI);
  LDSymbol S(Sym);
  Info.setOutSymbol(&S);
  return Info.getDecoratedName(Config.getOptions().shouldDemangle());
}

void NamePool::addUndefinedELFSymbol(InputFile *I, std::string SymbolName,
                                     ResolveInfo::Visibility Vis) {
  // If we have a symbol already no need to add
  if (findInfo(SymbolName))
    return;
  Resolver::Result Result;
  insertSymbol(I, SymbolName, false, ResolveInfo::NoType,
               ResolveInfo::Undefined, ResolveInfo::Global, 0, 0, Vis, nullptr,
               Result, false /* postLTOPhase*/, false, 0, Config.getPrinter());
  // create a output LDSymbol
  LDSymbol *OutputSym =
      make<LDSymbol>(Result.Info, Config.getOptions().gcSections());
  Result.Info->setOutSymbol(OutputSym);
}
