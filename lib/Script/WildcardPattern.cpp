//===- WildcardPattern.cpp-------------------------------------------------===//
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

//===- WildcardPattern.cpp ------------------------------------------------===//
//===----------------------------------------------------------------------===//
#include "eld/Script/WildcardPattern.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Support/MsgHandling.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/Support/raw_ostream.h"
#include <optional>
#include <string>

using namespace eld;

//===----------------------------------------------------------------------===//
// WildcardPattern
//===----------------------------------------------------------------------===//
WildcardPattern::WildcardPattern(StrToken *Token, SortPolicy Policy,
                                 ExcludeFiles *Exclusions)
    : StrToken(Token->getName(), StrToken::Wildcard), PatternSortPolicy(Policy),
      ExcludedFiles(Exclusions) {
  if (Token->isQuoted())
    setQuoted();
  if (Token->isLeftQuoted())
    setLeftQuoted();
  if (Token->isRightQuoted())
    setRightQuoted();
  createGlobPattern(llvm::StringRef(Token->getName()));
}

WildcardPattern::WildcardPattern(llvm::StringRef Pattern, SortPolicy Policy,
                                 ExcludeFiles *Exclusions)
    : StrToken(std::string(Pattern), StrToken::Wildcard),
      PatternSortPolicy(Policy), ExcludedFiles(Exclusions) {
  createGlobPattern(Pattern);
}

WildcardPattern::~WildcardPattern() {}

bool WildcardPattern::hasGlob() const {
  if (getName().find_first_of("*?[]\\") == std::string::npos)
    return false;
  return true;
}

bool WildcardPattern::matched(llvm::StringRef Candidate, uint64_t Hash) const {
  if (hasHash())
    return getHashValue() == Hash;
  return matched(Candidate);
}

bool WildcardPattern::matched(llvm::StringRef Candidate) const {
  if (Candidate.empty())
    return false;

  if (Name == "*")
    return true;

  // It is added for GNU-compatiblity. A single backslash is an invalid glob
  // pattern and hence it should not match anything. Please note that the
  // '\' glob pattern should not even match '\'. To match '\', the glob
  // pattern should be '\\' (backslash needs to be escaped).
  if (Name == "\\")
    return false;

  return !getName().empty() && (CompiledPattern.match(Candidate));
}

void WildcardPattern::createGlobPattern(llvm::StringRef Pattern) {
  // A single backslash is an invalid glob pattern. It is supported for
  // GNU-compatibility.
  if (Pattern == "\\")
    return;
  auto E = llvm::GlobPattern::create(Pattern);
  if (!E)
    ASSERT(0, "Pattern cannot be created for " + Pattern.str());
  CompiledPattern = std::move(*E);
  if (!hasGlob())
    setHash(llvm::hash_combine(Pattern));
}

WildcardPattern *WildcardPattern::create(StrToken *Token, SortPolicy Policy,
                                         ExcludeFiles *Exclusions) {
  // A single backslash is an invalid glob pattern. It is supported for
  // GNU-compatibility.
  if (Token->getName() != "\\") {
    auto E = llvm::GlobPattern::create(llvm::StringRef(Token->getName()));
    if (!E) {
      DiagnosticEngine::ignoreLLVMError(E.takeError());
      return nullptr;
    }
  }
  return make<WildcardPattern>(Token, Policy, Exclusions);
}
