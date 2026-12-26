//===- WildcardPattern.h---------------------------------------------------===//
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

//===- WildcardPattern.h --------------------------------------------------===//
//===----------------------------------------------------------------------===//
#ifndef ELD_SCRIPT_WILDCARDPATTERN_H
#define ELD_SCRIPT_WILDCARDPATTERN_H

#include "eld/Script/StrToken.h"
#include "eld/Script/StringList.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/PluginAPI/Expected.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/GlobPattern.h"

#include <unordered_map>

namespace eld {

class ExcludeFiles;
/** \class WildcardPattern
 *  \brief This class defines the interfaces to Input Section Wildcard Patterns
 */

class WildcardPattern : public StrToken {
public:
  enum SortPolicy {
    SORT_NONE,
    SORT_BY_NAME,
    SORT_BY_ALIGNMENT,
    SORT_BY_NAME_ALIGNMENT,
    SORT_BY_ALIGNMENT_NAME,
    SORT_BY_INIT_PRIORITY,
    EXCLUDE
  };

public:
  explicit WildcardPattern(llvm::StringRef Pattern,
                           SortPolicy Policy = SORT_NONE,
                           ExcludeFiles *Exclusions = nullptr);

  explicit WildcardPattern(StrToken *Token, SortPolicy Policy = SORT_NONE,
                           ExcludeFiles *Exclusions = nullptr);

  ~WildcardPattern();

  static WildcardPattern *create(StrToken *Token, SortPolicy Policy = SORT_NONE,
                                 ExcludeFiles *Exclusions = nullptr);

  SortPolicy getSortPolicy() const { return PatternSortPolicy; }

  bool hasGlob() const;

  llvm::StringRef getPrefix() const {
    if (PatternIsPrefix)
      return llvm::StringRef(Name.c_str(), Name.length() - 1);
    return "";
  }

  bool isPrefix() const { return PatternIsPrefix; }

  bool isSuffix() const { return PatternIsSuffix; }

  llvm::StringRef getSuffix() const {
    if (PatternIsSuffix)
      return llvm::StringRef(Name.c_str() + 1, Name.length() - 1);
    return "";
  }

  llvm::StringRef getNoPrefixSuffix() const {
    llvm::StringRef Suffix = getSuffix();
    return llvm::StringRef(Suffix.data() + 1, Suffix.size() - 1);
  }

  static bool classof(const StrToken *ThisInputToken) {
    return ThisInputToken->getKind() == StrToken::Wildcard;
  }

  const ExcludeFiles *getExcludeFiles() const { return ExcludedFiles; }

  void setHash(uint64_t HashValue) {
    HasPatternHash = true;
    this->HashValue = HashValue;
  }

  uint64_t getHashValue() const { return HashValue; }

  bool hasHash() const { return HasPatternHash; }

  void setPrefix() { PatternIsPrefix = true; }

  void setSuffix() { PatternIsSuffix = true; }

  bool matched(llvm::StringRef Name) const;

  bool matched(llvm::StringRef Name, uint64_t Hash) const;

  void setID(size_t ID) { PatternID = ID; }

  bool isMatchAll() const { return Name == "*"; }

private:
  void createGlobPattern(llvm::StringRef Name);

private:
  SortPolicy PatternSortPolicy;
  ExcludeFiles *ExcludedFiles;
  uint64_t HashValue;
  bool HasPatternHash = false;
  bool PatternIsPrefix = false;
  bool PatternIsSuffix = false;
  size_t PatternID = 0;
  llvm::GlobPattern CompiledPattern;
};

} // namespace eld

#endif
