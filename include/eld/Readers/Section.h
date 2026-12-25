//===- Section.h-----------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#ifndef ELD_READERS_SECTION_H
#define ELD_READERS_SECTION_H

#include "eld/Config/GeneralOptions.h"
#include "eld/Input/InputFile.h"
#include "eld/Object/SectionMap.h"
#include "llvm/ADT/StringRef.h"
#include <string>

namespace eld {

class InputFile;
class DiagnosticEngine;

class Section {
public:
  enum Kind : uint8_t {
    Bitcode,
    CommonELF,
    EhFrame,
    EhFrameHdr,
    ELF,
    SFrame,
  };

  Section(Kind SectionKind, const std::string &SectionName,
          uint64_t SectionSize)
      : SectionKind(SectionKind), SectionName(SectionName),
        SectionSize(SectionSize),
        SectionNameHash(llvm::hash_combine(SectionName)) {}

  llvm::StringRef getName() const { return SectionName.data(); }

  virtual std::string getDecoratedName(const GeneralOptions &) const {
    return SectionName;
  }

  virtual uint64_t getSize() { return SectionSize; }

  virtual uint64_t getSize() const { return SectionSize; }

  virtual void setSize(uint64_t size) { SectionSize = size; }

  virtual ~Section() = default;

  // Helper functions to find Section Kind.
  bool isELF() const {
    const Kind CurrentKind = getSectionKind();
    return CurrentKind == Kind::CommonELF || CurrentKind == Kind::EhFrame ||
           CurrentKind == Kind::EhFrameHdr || CurrentKind == Kind::ELF ||
           CurrentKind == Kind::SFrame;
  }
  bool isBitcode() const { return getSectionKind() == Kind::Bitcode; }

  void setName(llvm::StringRef name) {
    SectionName = name.str();
    SectionNameHash = llvm::hash_combine(name);
  }

  void setInputFile(InputFile *File) { SourceFile = File; }

  InputFile *getInputFile() const { return SourceFile; }

  virtual bool hasOldInputFile() const { return false; }

  virtual InputFile *getOldInputFile() const { return nullptr; }

  InputFile *getOriginalInput() const {
    if (hasOldInputFile())
      return getOldInputFile();
    return getInputFile();
  }

  virtual uint32_t getAddrAlign() const { return 0; }

  // ----------------- Speedup Linkerscript processing -----------------------
  void setOutputSection(OutputSectionEntry *Entry) { OutputEntry = Entry; }

  virtual void setMatchedLinkerScriptRule(RuleContainer *rule) {
    MatchedRule = rule;
  }

  OutputSectionEntry *getOutputSection() const { return OutputEntry; }

  RuleContainer *getMatchedLinkerScriptRule() const { return MatchedRule; }

  uint64_t getSectionNameHash() const { return SectionNameHash; }

  virtual uint64_t getSectionHash() const {
    return llvm::hash_combine(SectionName, SectionKind,
                              getInputFile()->getInput()->decoratedPath());
  }

  Kind getSectionKind() const { return SectionKind; }

  //--------------------------gnu.linkonce signature ---------------------------
  llvm::StringRef getSignatureForLinkOnceSection() const;

protected:
  const Kind SectionKind;
  /// FIXME: this should be a StringRef
  std::string SectionName;
  /// Can this be removed entirely or made 32 bit?
  uint64_t SectionSize;
  /// FIXME: Next four fields are only relevant to input sections
  InputFile *SourceFile = nullptr;
  uint64_t SectionNameHash;
  OutputSectionEntry *OutputEntry = nullptr;
  RuleContainer *MatchedRule = nullptr;
};
} // namespace eld

#endif
