//===- RuleContainer.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Object/RuleContainer.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Readers/ELFSection.h"
#include "llvm/Support/Casting.h"

using namespace eld;

RuleContainer::RuleContainer(SectionMap *Parent, std::string SectionName,
                             InputSectDesc::Policy MatchPolicy,
                             WildcardPattern::SortPolicy SortPolicy)
    : MatchPolicy(MatchPolicy) {
  WildcardPattern *FilePattern = make<WildcardPattern>("*");
  Parent->getLinkerScript().registerWildCardPattern(FilePattern);
  MatchSpec.WildcardFilePattern = FilePattern;
  StringList *Sections = make<StringList>();
  WildcardPattern *SectionPattern = make<WildcardPattern>(
      Parent->getLinkerScript().saveString(SectionName), SortPolicy);
  Parent->getLinkerScript().registerWildCardPattern(SectionPattern);
  Sections->pushBack(SectionPattern);

  MatchSpec.WildcardSectionPattern = Sections;

  RuleSection =
      Parent->createELFSection(SectionName, LinkerSectionKind::Regular,
                               /*Type=*/0, /*Flags=*/0, /*EntSize=*/0);
  getSection()->setMatchedLinkerScriptRule(this);
}

RuleContainer::RuleContainer(SectionMap *Parent, const InputSectDesc &InputDesc)
    : MatchPolicy(InputDesc.getPolicy()), MatchSpec(InputDesc.getSpec()),
      InputDesc(&InputDesc) {
  RuleSection =
      Parent->createELFSection("", LinkerSectionKind::Regular, /*Type=*/0,
                               /*Flags=*/0, /*EntSize=*/0);
  getSection()->setMatchedLinkerScriptRule(this);
}

void RuleContainer::clearFragments() { getSection()->clearFragments(); }

void RuleContainer::init(ELFSection *SourceSection) {
  getSection()->setAddrAlign(SourceSection->getAddrAlign());
  getSection()->setType(SourceSection->getType());
  getSection()->setFlags(SourceSection->getFlags());
}

void RuleContainer::dumpMap(llvm::raw_ostream &OS) {
  OS << " [" << getMatchCount() << ":"
     << static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                             getMatchTime())
                             .count())
     << "]";
}

bool RuleContainer::hasContent() const {
  return getSection() && getSection()->hasFragments();
}

RuleContainer *RuleContainer::getNextRuleWithContent() const {
  RuleContainer *Result = this->getNextRule();
  while (Result) {
    if (Result->hasContent())
      return Result;
    Result = Result->getNextRule();
  }
  return Result;
}

Fragment *RuleContainer::getFirstFrag() const {
  return hasContent() ? RuleSection->getFrontFragment() : nullptr;
}

Fragment *RuleContainer::getLastFrag() const {
  return hasContent() ? RuleSection->getBackFragment() : nullptr;
}

void RuleContainer::updateMatchedSections(const Module &Module) {
  // Clear the vector of sections collected by the rules.
  for (OutputSectionEntry *OutSect :
       Module.getScript().getSectionMap().getOutputSections()) {
    for (RuleContainer *Rule : *OutSect)
      Rule->clearSections();
  }

  for (const InputFile *InputFile : Module.getObjectList()) {
    const ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(InputFile);
    for (Section *S : ObjFile->getSections()) {
      ELFSection *ELFSect = llvm::dyn_cast<ELFSection>(S);
      if (!ELFSect)
        continue;
      RuleContainer *R = S->getMatchedLinkerScriptRule();
      if (R)
        R->addMatchedSection(ELFSect);
    }
  }
}

std::string RuleContainer::getAsString() const {
  const auto *Desc = getInputDesc();
  if (!Desc)
    return "";
  std::string Description;
  llvm::raw_string_ostream Stream(Description);
  Desc->dumpMap(Stream, /*useColor=*/false, /*useNewLine=*/false);
  return Stream.str();
}
