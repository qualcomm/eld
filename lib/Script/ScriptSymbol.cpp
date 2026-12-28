//===- ScriptSymbol.cpp----------------------------------------------------===//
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

#include "eld/Script/ScriptSymbol.h"
#include "eld/Script/SymbolContainer.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/Memory.h"
#include "llvm/ADT/StringRef.h"
#include <cstdint>

using namespace eld;

//===----------------------------------------------------------------------===//
// ScriptSymbol
//===----------------------------------------------------------------------===//
ScriptSymbol::ScriptSymbol(const std::string &String)
    : WildcardPattern(Saver.save(String)) {}

eld::Expected<void> ScriptSymbol::activate() {
  assert(!SymbolContainer);
  SymbolContainer = eld::make<eld::SymbolContainer>(*this);
  return eld::Expected<void>();
}

void ScriptSymbol::addResolveInfoToContainer(const ResolveInfo *Info) const {
  assert(SymbolContainer);
  SymbolContainer->addResolveInfo(Info);
}

bool ScriptSymbol::matched(const ResolveInfo &Symbol) const {
  if (matches(Symbol)) {
    addResolveInfoToContainer(&Symbol);
    return true;
  }
  return false;
}

bool ScriptSymbol::matches(const ResolveInfo &Symbol) const {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  llvm::StringRef symbolName = Symbol.getNonVersionedName();
#else
  llvm::StringRef symbolName = Symbol.getNameData();
#endif
  uint64_t hash = llvm::hash_combine(symbolName);
  if ((hasHash() && getHashValue() == hash) ||
      WildcardPattern::matched(symbolName))
    return true;
  return false;
}

bool ScriptSymbol::matched(const ResolveInfo &Symbol,
                           llvm::StringRef DemangledName) const {
  if (matches(DemangledName)) {
    addResolveInfoToContainer(&Symbol);
    return true;
  }
  return false;
}

bool ScriptSymbol::matches(llvm::StringRef DemangledName) const {
  uint64_t Hash = llvm::hash_combine(DemangledName);
  if ((hasHash() && getHashValue() == Hash) ||
      WildcardPattern::matched(DemangledName))
    return true;
  return false;
}
