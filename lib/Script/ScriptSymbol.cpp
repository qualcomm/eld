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
ScriptSymbol::ScriptSymbol(const std::string &PString)
    : WildcardPattern(Saver.save(PString)) {}

eld::Expected<void> ScriptSymbol::activate() {
  assert(!symbolContainer);
  symbolContainer = eld::make<SymbolContainer>(*this);
  return eld::Expected<void>();
}

void ScriptSymbol::addResolveInfoToContainer(const ResolveInfo *info) const {
  assert(symbolContainer);
  symbolContainer->addResolveInfo(info);
}

bool ScriptSymbol::matched(const ResolveInfo &symbol) const {
  if (matches(symbol)) {
    addResolveInfoToContainer(&symbol);
    return true;
  }
  return false;
}

bool ScriptSymbol::matches(const ResolveInfo &symbol) const {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  llvm::StringRef symbolName = symbol.getNonVersionedName();
#else
  llvm::StringRef symbolName = symbol.getNameData();
#endif
  uint64_t hash = llvm::hash_combine(symbolName);
  if ((hasHash() && getHashValue() == hash) ||
      WildcardPattern::matched(symbolName))
    return true;
  return false;
}

bool ScriptSymbol::matched(const ResolveInfo &symbol,
                           llvm::StringRef demangledName) const {
  if (matches(demangledName)) {
    addResolveInfoToContainer(&symbol);
    return true;
  }
  return false;
}

bool ScriptSymbol::matches(llvm::StringRef demangledName) const {
  uint64_t Hash = llvm::hash_combine(demangledName);
  if ((hasHash() && getHashValue() == Hash) ||
      WildcardPattern::matched(demangledName))
    return true;
  return false;
}
