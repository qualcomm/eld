//===- ResolveInfo.cpp-----------------------------------------------------===//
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
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/ELFDynObjectFile.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/Support/ManagedStatic.h"
#include <string>

using namespace eld;

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
ParsedVersionedName eld::parseVersionedName(llvm::StringRef Name) {
  ParsedVersionedName R{Name, /*Version=*/llvm::StringRef(),
                        /*IsDefault=*/false, /*IsMalformed=*/false};
  auto At = Name.find('@');
  if (At == llvm::StringRef::npos)
    return R; // unversioned plain name.
  if (At == 0) {
    // Leading `@`, no base.
    return {{}, {}, false, true};
  }
  R.Base = Name.substr(0, At);
  llvm::StringRef Rest = Name.substr(At + 1);
  if (!Rest.empty() && Rest.front() == '@') {
    R.IsDefault = true;
    Rest = Rest.substr(1);
  }
  if (Rest.empty() || Rest.contains('@')) {
    // "bar@", "bar@@", or extra `@` in the version part.
    return {{}, {}, false, true};
  }
  R.Version = Rest;
  return R;
}
#endif

/// g_NullResolveInfo - a pointer to Null
static ResolveInfo GNullResolveInfo;

//===----------------------------------------------------------------------===//
// ResolveInfo
//===----------------------------------------------------------------------===//
ResolveInfo::ResolveInfo() = default;

ResolveInfo::ResolveInfo(llvm::StringRef Name) : SymbolName(Name) {}

ResolveInfo::~ResolveInfo() = default;

void ResolveInfo::override(const ResolveInfo &FromSymbol, bool OverrideOrigin) {
  setSize(FromSymbol.getSize());
  setValue(FromSymbol.getValue(), false);
  overrideAttributes(FromSymbol);
  if (OverrideOrigin) {
    setResolvedOrigin(FromSymbol.getResolvedOrigin());
    setAlias(FromSymbol.getAlias());
  }
}

void ResolveInfo::overrideAttributes(const ResolveInfo &FromSymbol) {
  // Do not override visibility
  auto V = getVisibility();
  bool P = shouldPreserve();
  // exportToDyn should stay true after overriding if
  // the overriding symbol can be a preemptible symbol.
  bool PrevExportToDyn = exportToDyn();
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  // OR-preserve the default-version flag: if either side claimed the symbol
  // is the default version of its base, the survivor keeps the identity.
  bool PrevDefaultVersion = isDefaultVersion();
#endif
  SymbolBits &= ~ResolveMask;
  SymbolBits |= (FromSymbol.getBitfield() & ResolveMask);
  shouldPreserve(P);
  setVisibility(V);
  if (PrevExportToDyn && FromSymbol.canBePreemptible())
    setExportToDyn();
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (PrevDefaultVersion || FromSymbol.isDefaultVersion())
    setDefaultVersion(true);
#endif
}

/// overrideVisibility - override the visibility
///   always use the most strict visibility
void ResolveInfo::overrideVisibility(const ResolveInfo &FromSymbol) {
  //
  // The rule for combining visibility is that we always choose the
  // most constrained visibility.  In order of increasing constraint,
  // visibility goes PROTECTED, HIDDEN, INTERNAL.  This is the reverse
  // of the numeric values, so the effect is that we always want the
  // smallest non-zero value.
  //
  // enum {
  //   STV_DEFAULT = 0,
  //   STV_INTERNAL = 1,
  //   STV_HIDDEN = 2,
  //   STV_PROTECTED = 3
  // };

  assert(!isDyn());
  Visibility FromVis = FromSymbol.getVisibility();
  Visibility CurVis = getVisibility();
  if (0 != FromVis) {
    if (0 == CurVis)
      setVisibility(FromVis);
    else if (CurVis > FromVis)
      setVisibility(FromVis);
  }
}

void ResolveInfo::setRegular() { SymbolBits &= (~DynamicFlag); }

void ResolveInfo::setDynamic() { SymbolBits |= DynamicFlag; }

void ResolveInfo::setSource(bool IsSymbolInDynamicLibrary) {
  if (IsSymbolInDynamicLibrary)
    SymbolBits |= DynamicFlag;
  else
    SymbolBits &= (~DynamicFlag);
}

void ResolveInfo::setExportToDyn() { SymbolBits |= ExportDynFlag; }
void ResolveInfo::clearExportToDyn() { SymbolBits &= ~ExportDynFlag; }

void ResolveInfo::setType(uint32_t Type) {
  SymbolBits &= ~TypeMask;
  SymbolBits |= ((Type << TypeOffset) & TypeMask);
}

void ResolveInfo::setDesc(uint32_t Desc) {
  SymbolBits &= ~DescMask;
  SymbolBits |= ((Desc << DescOffset) & DescMask);
}

void ResolveInfo::setBinding(uint32_t Binding) {
  SymbolBits &= ~BindingMask;
  if (Binding == Local || Binding == Absolute)
    SymbolBits |= LocalFlag;
  if (Binding == Weak || Binding == Absolute)
    SymbolBits |= WeakFlag;
}

void ResolveInfo::setReserved(uint32_t Reserved) {
  SymbolBits &= ~ReservedMask;
  SymbolBits |= ((Reserved << ReservedOffset) & ReservedMask);
}

void ResolveInfo::setOther(uint32_t Other) {
  setVisibility(static_cast<ResolveInfo::Visibility>(Other & 0x3));
}

void ResolveInfo::setVisibility(ResolveInfo::Visibility Visibility) {
  SymbolBits &= ~VisibilityMask;
  SymbolBits |= Visibility << VisibilityOffset;
}

void ResolveInfo::setIsSymbol(bool IsSymbol) {
  if (IsSymbol)
    SymbolBits |= SymbolFlag;
  else
    SymbolBits &= ~SymbolFlag;
}

bool ResolveInfo::isNull() const { return (this == null()); }

ResolveInfo *ResolveInfo::null() { return &GNullResolveInfo; }

bool ResolveInfo::isDyn() const {
  return (DynamicFlag == (SymbolBits & DynMask));
}

bool ResolveInfo::isUndef() const {
  return (UndefineFlag == (SymbolBits & DescMask));
}

bool ResolveInfo::isDefine() const {
  return (DefineFlag == (SymbolBits & DescMask));
}

bool ResolveInfo::isCommon() const {
  return (CommonFlag == (SymbolBits & DescMask));
}

bool ResolveInfo::isHidden() const {
  return getVisibility() == ResolveInfo::Hidden;
}

bool ResolveInfo::isProtected() const {
  return getVisibility() == ResolveInfo::Protected;
}

// isGlobal - [L,W] == [0, 0]
bool ResolveInfo::isGlobal() const {
  return (GlobalFlag == (SymbolBits & BindingMask));
}

// isWeak - [L,W] == [0, 1]
bool ResolveInfo::isWeak() const {
  return (WeakFlag == (SymbolBits & BindingMask));
}

// isLocal - [L,W] == [1, 0]
bool ResolveInfo::isLocal() const {
  return (LocalFlag == (SymbolBits & BindingMask));
}

// isAbsolute - [L,W] == [1, 1]
bool ResolveInfo::isAbsolute() const {
  return (AbsoluteFlag == (SymbolBits & BindingMask));
}

bool ResolveInfo::isSymbol() const {
  return (SymbolFlag == (SymbolBits & SymbolMask));
}

bool ResolveInfo::isString() const {
  return (StringFlag == (SymbolBits & SymbolMask));
}

bool ResolveInfo::exportToDyn() const {
  return (ExportDynFlag == (SymbolBits & ExportDynMask));
}

uint32_t ResolveInfo::getType() const {
  return (SymbolBits & TypeMask) >> TypeOffset;
}

uint32_t ResolveInfo::getDesc() const {
  return (SymbolBits & DescMask) >> DescOffset;
}

uint32_t ResolveInfo::getBinding() const {
  if (SymbolBits & LocalMask) {
    if (SymbolBits & GlobalMask) {
      return ResolveInfo::Absolute;
    }
    return ResolveInfo::Local;
  }
  return SymbolBits & GlobalMask;
}

uint32_t ResolveInfo::reserved() const {
  return (SymbolBits & ReservedMask) >> ReservedOffset;
}

ResolveInfo::Visibility ResolveInfo::getVisibility() const {
  return static_cast<ResolveInfo::Visibility>((SymbolBits & VisibilityMask) >>
                                              VisibilityOffset);
}

void ResolveInfo::setResolvedOrigin(InputFile *Input) {
  SymbolResolvedOrigin = Input;
}

std::string ResolveInfo::infoAsString() const {
  uint32_t SymType = getType();
  std::string ResolveType;
  if (isBitCode())
    ResolveType = "(BITCODE)";
  else
    ResolveType = "(ELF)";
  switch (SymType) {
  case NoType:
    ResolveType += "(NOTYPE)";
    break;
  case Object:
    ResolveType += "(OBJECT)";
    break;
  case Function:
    ResolveType += "(FUNCTION)";
    break;
  case File:
    ResolveType += "(FILE)";
    break;
  case CommonBlock:
    ResolveType += "(COMMONBLOCK)";
    break;
  case Section:
    ResolveType += "(SECTION)";
    break;
  case ThreadLocal:
    ResolveType += "(TLS)";
    break;
  default:
    ResolveType += "Unknown";
  }
  uint32_t Symdesc = getDesc();
  switch (Symdesc) {
  case Undefined:
    ResolveType += "(UNDEFINED)";
    break;
  case Define:
    ResolveType += "(DEFINE)";
    break;
  case Common:
    ResolveType += "(COMMON)";
    break;
  default:
    ResolveType += "(UNKNOWN)";
    break;
  }
  uint32_t SymBinding = getBinding();
  switch (SymBinding) {
  case Global:
    ResolveType += "[Global]";
    break;
  case Weak:
    ResolveType += "[Weak]";
    break;
  case Local:
    ResolveType += "[Local]";
    break;
  case Absolute:
    ResolveType += "[Absolute]";
    break;
  default:
    ResolveType += "[Unknown]";
    break;
  }
  uint32_t SymVisibility = getVisibility();
  switch (SymVisibility) {
  case Default:
    ResolveType += "{DEFAULT}";
    break;
  case Internal:
    ResolveType += "{INTERNAL}";
    break;
  case Hidden:
    ResolveType += "{HIDDEN}";
    break;
  case Protected:
    ResolveType += "{PROTECTED}";
    break;
  default:
    break;
  }
  if (isDyn())
    ResolveType += "{DYN}";
  if (shouldPreserve())
    ResolveType += "{PRESERVE}";
  if (getOutputSymbol() && getOutputSymbol()->shouldIgnore())
    ResolveType += "{IGNORE}";
  return ResolveType;
}

llvm::StringRef ResolveInfo::getVisibilityString() const {
  switch (getVisibility()) {
  case Internal:
    return "internal";
  case Protected:
    return "protected";
  case Hidden:
    return "hidden";
  default:
    break;
  }
  return "default";
}

bool ResolveInfo::hasContextualLabel() const {
  return getResolvedOrigin() && getResolvedOrigin()->getInput() &&
         getOutputSymbol() && getOutputSymbol()->hasFragRef() &&
         getOwningSection();
}

std::string ResolveInfo::getContextualLabel() const {
  return std::to_string(getResolvedOrigin()->getInput()->getInputOrdinal()) +
         "_" + std::to_string(getOwningSection()->getIndex()) + "_";
}

std::string ResolveInfo::getDecoratedName(bool DoDeMangle) const {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  return getDecoratedName(DoDeMangle, isDefaultVersion());
#else
  return getDecoratedName(DoDeMangle, /*IsDefaultVersion=*/false);
#endif
}

std::string ResolveInfo::getDecoratedName(bool DoDeMangle,
                                          bool IsDefaultVersion) const {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  // Render the GNU-visible versioned form: `bar@@V1` when default-versioned
  // and `bar@V1` when not.
  std::string BaseName = std::string(getNameData());
  std::string VersionSuffix;
  if (hasVersionInName()) {
    ParsedVersionedName P = parseVersionedName(getNameData());
    if (!P.IsMalformed && !P.Version.empty()) {
      const llvm::StringRef Sep = IsDefaultVersion ? "@@" : "@";
      BaseName = P.Base.str();
      VersionSuffix = (Sep + P.Version).str();
    }
  }
  std::string DecoratedName =
      DoDeMangle ? eld::string::getDemangledName(BaseName) : BaseName;
  DecoratedName += VersionSuffix;
#else
  std::string DecoratedName = getNameData();
  if (DoDeMangle)
    DecoratedName = eld::string::getDemangledName(getNameData());
#endif
  std::optional<std::string> AuxSymName;
  if (ObjectFile *ObjFile =
          llvm::dyn_cast_or_null<ObjectFile>(SymbolResolvedOrigin))
    if (OutputSymbol)
      AuxSymName =
          ObjFile->getAuxiliarySymbolName(OutputSymbol->getSymbolIndex());
  if (AuxSymName) {
    std::string AuxName = AuxSymName.value();
    if (DoDeMangle) {
      AuxName = eld::string::getDemangledName(AuxName);
    }
    DecoratedName += "(" + AuxName + ")";
  }
  return DecoratedName;
}

ELFSection *ResolveInfo::getOwningSection() const {
  return getOutputSymbol()->getFragRef()->getFragment()->getOwningSection();
}

std::string ResolveInfo::getResolvedPath() const {
  return getResolvedOrigin()->getInput()->decoratedPath();
}

bool ResolveInfo::canBePreemptible() const {
  return !isLocal() && getVisibility() == ResolveInfo::Visibility::Default;
}
