//===- SectionMap.cpp------------------------------------------------------===//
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
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticInfos.h"
#include "eld/Input/ArchiveMemberInput.h"
#include "eld/Input/Input.h"
#include "eld/Input/ObjectFile.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/PluginAPI/PluginBase.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/EhFrameHdrSection.h"
#include "eld/Readers/EhFrameSection.h"
#include "eld/Readers/SFrameSection.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Script/OutputSectData.h"
#include "eld/Script/StringList.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/Casting.h"
#include <filesystem>
using namespace eld;
using namespace llvm;

SectionMap::SectionMap(LinkerScript &L, const LinkerConfig &Config,
                       LayoutInfo *LayoutInfo)
    : MLinkerScript(L), ThisConfig(Config),
      IsSectionTracingRequested(
          Config.getOptions().isSectionTracingRequested()),
      MLayoutInfo(LayoutInfo) {
  auto SentinelResult = insert("", "");
  SentinelResult.first.second->setRuleHash(
      llvm::hash_combine(std::string(""), std::string(""), uint64_t(0)));
  MPrinter = Config.getPrinter();
}
SectionMap::~SectionMap() {
  MOutputSectionEntryDescList.clear();
  SpecialSections.clear();
  MEntrySections.clear();
}

// Find section by name.
ELFSection *SectionMap::find(std::string POutputSection) {
  for (auto Out = MOutputSectionEntryDescList.begin(),
            OutEnd = MOutputSectionEntryDescList.end();
       Out != OutEnd; ++Out) {
    if ((*Out)->name().compare(POutputSection) == 0)
      return (*Out)->getSection();
  }
  return nullptr;
}

// Find section by type.
ELFSection *SectionMap::find(uint32_t SectionType) {
  for (auto Out = MOutputSectionEntryDescList.begin(),
            OutEnd = MOutputSectionEntryDescList.end();
       Out != OutEnd; ++Out) {
    if ((*Out)->getSection()->getType() == SectionType)
      return (*Out)->getSection();
  }
  return nullptr;
}

SectionMap::OutputSectionEntryDescList::iterator
SectionMap::findIter(std::string POutputSection) {
  auto Out = MOutputSectionEntryDescList.begin();
  auto OutEnd = MOutputSectionEntryDescList.end();
  for (; Out != OutEnd; ++Out) {
    if ((*Out)->name().compare(POutputSection) == 0)
      return Out;
  }
  return OutEnd;
}

SectionMap::mapping
SectionMap::findIn(OutputSectionEntryDescList::iterator OutBegin,
                   std::string PInputFile, const ELFSection &CurInputSection,
                   bool IsArchive, std::string Name, uint64_t InputSectionHash,
                   uint64_t InputFileHash, uint64_t NameHash) {
  bool IsCommonSection = llvm::isa<CommonELFSection>(&CurInputSection);
  for (auto Out = OutBegin, OutEnd = MOutputSectionEntryDescList.end();
       Out != OutEnd; ++Out) {
    OutputSectionEntry::iterator In, InBegin = (*Out)->begin(),
                                     InEnd = (*Out)->end();
    for (In = InBegin; In != InEnd; ++In) {
      if (matched(**In, nullptr, PInputFile, CurInputSection.name().str(),
                  IsArchive, Name, InputSectionHash, InputFileHash, NameHash,
                  IsCommonSection))
        return std::make_pair(*Out, *In);
    }
  }
  return std::make_pair(nullptr, nullptr);
}

SectionMap::mapping SectionMap::findOnlyIn(
    OutputSectionEntryDescList::iterator Out, std::string PInputFile,
    const ELFSection &CurInputSection, bool IsArchive, std::string Name,
    uint64_t InputSectionHash, uint64_t InputFileHash, uint64_t NameHash) {
  OutputSectionEntry::iterator In, InBegin = (*Out)->begin(),
                                   InEnd = (*Out)->end();
  bool IsCommonSection = llvm::isa<CommonELFSection>(&CurInputSection);
  RuleContainer *Special = nullptr;
  for (In = InBegin; In != InEnd; ++In) {
    if ((*In)->isSpecial())
      Special = (*In);
    if (matched(**In, nullptr, PInputFile, CurInputSection.name().str(),
                IsArchive, Name, InputSectionHash, InputFileHash, NameHash,
                IsCommonSection))
      return std::make_pair(*Out, *In);
  }
  // If nothing matches, match the special rule.
  return std::make_pair(*Out, Special);
}

std::pair<SectionMap::mapping, bool>
SectionMap::insert(std::string pInputSection, std::string pOutputSection,
                   InputSectDesc::Policy pPolicy,
                   WildcardPattern::SortPolicy SortPolicy) {
  auto out = MOutputSectionEntryDescList.begin();
  auto OutEnd = MOutputSectionEntryDescList.end();
  for (; out != OutEnd; ++out) {
    if ((*out)->name().compare(pOutputSection) == 0)
      break;
  }
  if (out != MOutputSectionEntryDescList.end()) {
    OutputSectionEntry::iterator In, InBegin = (*out)->begin(),
                                     InEnd = (*out)->end();
    for (In = InBegin; In != InEnd; ++In) {
      if ((*In)->getSection()->name().compare(pInputSection) == 0)
        break;
    }

    if (In != (*out)->end()) {
      if (IsSectionTracingRequested &&
          ThisConfig.getOptions().traceSection((*In)->getSection())) {
        ThisConfig.raise(Diag::section_mapping_info)
            << (*In)->getSection()->getDecoratedName(ThisConfig.getOptions())
            << (*out)->getSection()->getDecoratedName(ThisConfig.getOptions());
      }

      return std::make_pair(std::make_pair(*out, *In), false);
    }
    auto input = make<RuleContainer>(this, pInputSection, pPolicy, SortPolicy);
    input->getSection()->setOutputSection(*out);
    if (IsSectionTracingRequested &&
        ThisConfig.getOptions().traceSection(input->getSection())) {
      ThisConfig.raise(Diag::section_mapping_info)
          << input->getSection()->getDecoratedName(ThisConfig.getOptions())
          << (*out)->getSection()->getDecoratedName(ThisConfig.getOptions());
    }
      input->getSection()->setMatchedLinkerScriptRule(input);
      (*out)->append(input);

      if ((*out)->getLastRule())
        (*out)->getLastRule()->setNextRule(input);
      (*out)->setLastRule(input);

      if ((pPolicy == InputSectDesc::SpecialKeep) ||
          (pPolicy == InputSectDesc::SpecialNoKeep))
        SpecialSections[pOutputSection] = std::make_pair(*out, input);
      return std::make_pair(std::make_pair(*out, input), true);
  }

  auto *Output = make<OutputSectionEntry>(this, pOutputSection);
  MOutputSectionEntryDescList.push_back(Output);
  MLinkerScript.applyPendingOutputSectionInsertionsForAnchor(*this,
                                                             Output->name());
  auto *Input = make<RuleContainer>(this, pInputSection, pPolicy, SortPolicy);
  Input->getSection()->setOutputSection(Output);
  if (IsSectionTracingRequested &&
      ThisConfig.getOptions().traceSection(Input->getSection())) {
    ThisConfig.raise(Diag::section_mapping_info)
        << Input->getSection()->getDecoratedName(ThisConfig.getOptions())
        << Output->getSection()->getDecoratedName(ThisConfig.getOptions());
  }
  Input->getSection()->setMatchedLinkerScriptRule(Input);
  Output->append(Input);

  if (Output->getLastRule())
    Output->getLastRule()->setNextRule(Input);
  Output->setLastRule(Input);

  if ((pPolicy == InputSectDesc::SpecialKeep) ||
      (pPolicy == InputSectDesc::SpecialNoKeep)) {
    SpecialSections[pOutputSection] = std::make_pair(Output, Input);
  }

  return std::make_pair(std::make_pair(Output, Input), true);
}

std::pair<SectionMap::mapping, bool>
SectionMap::insert(const InputSectDesc &pInputDesc,
                   OutputSectDesc &POutputDesc) {
  auto out = MOutputSectionEntryDescList.begin();
  auto OutEnd = MOutputSectionEntryDescList.end();
  for (; out != OutEnd; ++out) {
    if ((*out)->name().compare(POutputDesc.name()) == 0 &&
        (*out)->prolog() == POutputDesc.prolog() &&
        (*out)->epilog() == POutputDesc.epilog())
      break;
  }
  if (out != MOutputSectionEntryDescList.end()) {
    bool IsOutputSectionData = llvm::isa<OutputSectData>(&pInputDesc);

    OutputSectionEntry::iterator In, InBegin = (*out)->begin(),
                                     InEnd = (*out)->end();

    // We always need to create a new rule for explicit output
    // section data to ensure correct placement.
    In = (IsOutputSectionData ? InEnd : InBegin);

    // FIXME: Report a warning (-Wlinker-script) if an output section
    // description contain multiple same input section descriptions.
    for (; In != InEnd; ++In) {
      if ((*In)->policy() == pInputDesc.policy() &&
          (*In)->spec() == pInputDesc.spec())
        break;
    }

    if (In != (*out)->end()) {
      if (IsSectionTracingRequested &&
          ThisConfig.getOptions().traceSection((*In)->getSection())) {
        ThisConfig.raise(Diag::section_mapping_info)
            << (*In)->getSection()->getDecoratedName(ThisConfig.getOptions())
            << (*out)->getSection()->getDecoratedName(ThisConfig.getOptions());
      }
      return std::make_pair(std::make_pair(*out, *In), false);
    }
    auto input = make<RuleContainer>(this, pInputDesc);
    input->getSection()->setOutputSection(*out);
    if (IsSectionTracingRequested &&
        ThisConfig.getOptions().traceSection(input->getSection())) {
      ThisConfig.raise(Diag::section_mapping_info)
          << input->getSection()->getDecoratedName(ThisConfig.getOptions())
          << (*out)->getSection()->getDecoratedName(ThisConfig.getOptions());
    }
      input->getSection()->setMatchedLinkerScriptRule(input);
      if (pInputDesc.isSpecial())
        SpecialSections[(*out)->name().str()] = std::make_pair(*out, input);
      (*out)->append(input);
      if ((*out)->getLastRule())
        (*out)->getLastRule()->setNextRule(input);
      (*out)->setLastRule(input);
      return std::make_pair(std::make_pair(*out, input), true);
  }

  auto *Output = make<OutputSectionEntry>(this, POutputDesc);
  MOutputSectionEntryDescList.push_back(Output);
  MLinkerScript.applyPendingOutputSectionInsertionsForAnchor(*this,
                                                             Output->name());
  auto *Input = make<RuleContainer>(this, pInputDesc);

  Input->getSection()->setOutputSection(Output);
  if (IsSectionTracingRequested &&
      ThisConfig.getOptions().traceSection(Input->getSection())) {
    ThisConfig.raise(Diag::section_mapping_info)
        << Input->getSection()->getDecoratedName(ThisConfig.getOptions())
        << Output->getSection()->getDecoratedName(ThisConfig.getOptions());
  }
  Input->getSection()->setMatchedLinkerScriptRule(Input);
  Output->append(Input);

  if (Output->getLastRule())
    Output->getLastRule()->setNextRule(Input);
  Output->setLastRule(Input);

  if (pInputDesc.isSpecial()) {
    SpecialSections[Output->name().str()] = std::make_pair(Output, Input);
  }

  return std::make_pair(std::make_pair(Output, Input), true);
}

SectionMap::OutputSectionEntryDescList::iterator
SectionMap::insert(OutputSectionEntryDescList::iterator PPosition,
                   ELFSection *PSection) {
  auto *Output = make<OutputSectionEntry>(this, PSection->name().str());
  auto *Input =
      make<RuleContainer>(this, PSection->name().str(), InputSectDesc::NoKeep);
  Input->getSection()->setOutputSection(Output);
  if (IsSectionTracingRequested &&
      ThisConfig.getOptions().traceSection(Input->getSection())) {
    ThisConfig.raise(Diag::section_mapping_info)
        << Input->getSection()->getDecoratedName(ThisConfig.getOptions())
        << Output->getSection()->getDecoratedName(ThisConfig.getOptions());
  }
  Input->getSection()->setMatchedLinkerScriptRule(Input);
  Output->append(Input);

  if (Output->getLastRule())
    Output->getLastRule()->setNextRule(Input);
  Output->setLastRule(Input);

  Output->setSection(PSection);
  auto It = MOutputSectionEntryDescList.insert(PPosition, Output);
  MLinkerScript.applyPendingOutputSectionInsertionsForAnchor(*this,
                                                             Output->name());
  return It;
}

SectionMap::OutputSectionEntryDescList::iterator
SectionMap::insert(OutputSectionEntryDescList::iterator PPosition,
                   OutputSectionEntry *PSection) {
  auto It = MOutputSectionEntryDescList.insert(PPosition, PSection);
  MLinkerScript.applyPendingOutputSectionInsertionsForAnchor(*this,
                                                             PSection->name());
  return It;
}

// pInputFile is the full path used in archive match and
// name is the name of object
bool SectionMap::matched(const RuleContainer &PInput, InputFile *I,
                         std::string const &PInputFile,
                         StringRef CurInputSection, bool IsArchive,
                         std::string const &Name, uint64_t InputSectionHash,
                         uint64_t FileNameHash, uint64_t NameHash,
                         bool IsCommonSection) const {

  bool MatchedArchiveMember = false;

  if (IsArchive && PInput.spec().isNonArchiveFile())
    return false;

  if (PInput.spec().isArchive()) {
    if (!IsArchive)
      return false;
    if (PInput.spec().hasArchiveMember()) {
      const WildcardPattern &ArchiveMemPattern = PInput.spec().archiveMember();
      bool Res = false;
      const ArchiveMemberInput *AMI =
          llvm::dyn_cast<ArchiveMemberInput>(I->getInput());
      if (!Res && AMI && AMI->getArchiveFile()->isThin() &&
          ThisConfig.getOptions()
              .isThinArchiveRuleMatchingCompatibilityEnabled()) {
        std::string Filename =
            std::filesystem::path(Name).filename().string();
        llvm::hash_code FilenameHash = Input::computeFilePathHash(Filename);
        Res = matched(ArchiveMemPattern, Filename, FilenameHash);
      } else
        Res = matched(ArchiveMemPattern, Name, NameHash);
      if (!Res)
        return false;
    }
  }

  if (IsArchive && PInput.spec().hasFile()) {
    const WildcardPattern &FilePattern = PInput.spec().file();
    if (PInput.spec().isArchive() || FilePattern.hasGlob())
      MatchedArchiveMember = matched(FilePattern, Name, NameHash);
  }

  if (!MatchedArchiveMember && PInput.spec().hasFile()) {
    bool Res = matched(PInput.spec().file(), PInputFile, FileNameHash);
    if (!Res)
      return false;
  }

  bool DoOnce = false;
  bool MatchedRule = false;

  if (PInput.spec().hasSections()) {
    for (auto *Sect : PInput.spec().sections().tokens()) {
      const WildcardPattern &Pattern = llvm::cast<WildcardPattern>(*Sect);
      ExcludeFiles EF(PInput.spec().getExcludeFiles(), Pattern.excludeFiles());
      if (!EF.empty() && !DoOnce) {
        // Try to do only for Archive files and Archive patterns. If the Spec is
        // an archive and this matches any archive member, just reject and move
        // on to the next rule.
        DoOnce = true;
        if (PInput.spec().isArchive() && IsArchive && MatchedArchiveMember)
          MatchedRule = true;
      }

      // Match the Input file with the pattern and the Archive member with the
      // pattern, if both match only then try to match the section.
      if (!EF.empty() && DoOnce && MatchedRule)
        return false;

      // Reject matches against the archive itself but allow
      // a pattern that matches the archive member name.
      if (!MatchedArchiveMember && EF.empty() && PInput.spec().hasFile() &&
          PInput.spec().file().name() != "*" && IsArchive &&
          !PInput.spec().isArchive())
        return false;

      if (matchedSections(Pattern, Name, PInputFile,
                          CurInputSection, IsArchive, InputSectionHash,
                          FileNameHash, NameHash, IsCommonSection, EF)) {
        return true;
      }
    }
  }

  return false;
}

WildcardPattern SectionMap::getWithSyntacticSugarForCommonPattern(
    const WildcardPattern &Pattern) {
  WildcardPattern UpdatedPattern =
      llvm::StringSwitch<WildcardPattern>(Pattern.name())
          .Case("COMMON", WildcardPattern("COMMON.*", Pattern.sortPolicy(),
                                          /*pExcludeFileList=*/nullptr))
          .Case(".scommon.1",
                WildcardPattern(".scommon.1.*", Pattern.sortPolicy(),
                                /*pExcludeFileList=*/nullptr))
          .Case(".scommon.2",
                WildcardPattern(".scommon.2.*", Pattern.sortPolicy(),
                                /*pExcludeFileList=*/nullptr))
          .Case(".scommon.4",
                WildcardPattern(".scommon.4.*", Pattern.sortPolicy(),
                                /*pExcludeFileList=*/nullptr))
          .Case(".scommon.8",
                WildcardPattern(".scommon.8.*", Pattern.sortPolicy(),
                                /*pExcludeFileList=*/nullptr))
          .Default(Pattern);

  return UpdatedPattern;
}

// Match the wild section with the input section name.
// pPattern - The wildcard from input descriptor in linker script
// pName - The actual name of the file
// pFilename - full native filesystem path name for archive match
// pInputSection - the section we are trying to merge/find
// isArchive - used to denote if the file we are matching against is archive.
bool SectionMap::matchedSections(
    const WildcardPattern &PPattern, std::string const &PName,
    std::string const &PFilename, StringRef CurInputSection, bool IsArchive,
    uint64_t InputSectionHash, uint64_t FileNameHash, uint64_t NameHash,
    bool IsCommonSection, const ExcludeFiles &EF) const {
  bool Match = false;
  if (LLVM_UNLIKELY(IsCommonSection)) {
    WildcardPattern Pattern = getWithSyntacticSugarForCommonPattern(PPattern);
    Match = matched(Pattern, CurInputSection, InputSectionHash);
  } else {
    Match = matched(PPattern, CurInputSection, InputSectionHash);
  }
  if (Match) {
    if (!EF.empty()) {
      for (auto *Elem : EF.patterns()) {
        if (IsArchive && Elem->isNonArchiveFile())
          continue;
        const WildcardPattern *ArchivePattern = Elem->archive();
        bool ArchiveMatchWithFileName = false;
        if (ArchivePattern) {
          ArchiveMatchWithFileName =
              matched(*ArchivePattern, PFilename, FileNameHash);
        }

        bool FileMatchWithMemberName = false;
        bool FileMatchWithFileName = false;
        const WildcardPattern *FilePattern = Elem->file();
        if (FilePattern) {
          FileMatchWithMemberName = matched(*FilePattern, PName, NameHash);
          FileMatchWithFileName = matched(*FilePattern, PFilename, FileNameHash);
        }
        // It matches patterns such as: '<ArchivePattern>:<MemberPattern>'
        if (IsArchive && (Elem)->isFileInArchive() &&
            ArchiveMatchWithFileName && FileMatchWithMemberName)
          return false;

        // It matches patterns such as: '<ArchivePattern>:'
        if (IsArchive && (Elem)->isArchive() && ArchiveMatchWithFileName &&
            !(Elem)->isFileInArchive())
          return false;

        // It matches patterns such as: '<MemberPattern>'
        if (IsArchive && (Elem)->file() && !Elem->isArchive() &&
            FileMatchWithMemberName)
          return false;

        // Match the input filename only when no archive pattern is specified.
        if (!Elem->isArchive() && Elem->file() && FileMatchWithFileName)
          return false;
      }
    }
  }
  return Match;
}

bool SectionMap::matched(const WildcardPattern &PPattern, StringRef PName,
                         uint64_t NameHash) const {
  // If the pattern to search doesnot contain any wildcards, then
  // just use the hash to compare.
  if (PPattern.hasHash())
    return NameHash == PPattern.hashValue();
  return PPattern.matched(PName, NameHash);
}

SectionMap::OutputSectionEntryDescList
SectionMap::getOutputSectionEntrySectionsForPluginType(plugin::Plugin::Type T) {
  OutputSectionEntryDescList OList;

  for (auto *O : outputSections()) {
    eld::Plugin *P = O->prolog().getPlugin();
    if (!P)
      continue;
    if (P->getType() != T)
      continue;
    OList.push_back(O);
  }
  return OList;
}

ELFSection *SectionMap::createOutputSectionEntry(std::string Section,
                                                 LinkerSectionKind Kind,
                                                 uint32_t Type, uint32_t Flag,
                                                 uint32_t Align) {
  OutputSectionEntry *Output =
      make<OutputSectionEntry>(this, Section, Kind, Type, Flag, Align);
  return Output->getSection();
}

ELFSection *SectionMap::createELFSection(const std::string &Name,
                                         LinkerSectionKind K, uint32_t Type,
                                         uint32_t Flags, uint32_t EntSize) {
  return make<ELFSection>(K, Name, Flags, EntSize, /*AddrAlign=*/0, Type,
                          /*Info=*/0,
                          /*Link=*/nullptr,
                          /*Size=*/0, /*PAddr=*/0);
}

ELFSection *SectionMap::createEhFrameSection(std::string Section, uint32_t Type,
                                             uint32_t Flag, uint32_t EntSize,
                                             uint64_t Size) {
  return make<EhFrameSection>(Section, ThisConfig.getDiagEngine(), Type, Flag,
                              EntSize, Size);
}

ELFSection *SectionMap::createSFrameSection(std::string Section, uint32_t Type,
                                            uint32_t Flag, uint32_t EntSize,
                                            uint64_t Size) {
  return make<SFrameSection>(Section, ThisConfig.getDiagEngine(), Type, Flag,
                             EntSize, Size);
}

EhFrameHdrSection *SectionMap::createEhFrameHdrSection(std::string Section,
                                                       uint32_t Type,
                                                       uint32_t Flag,
                                                       uint32_t EntSize,
                                                       uint64_t Size) {
  return make<EhFrameHdrSection>(Section, Type, Flag, EntSize, Size);
}

OutputSectionEntry *
SectionMap::findOutputSectionEntry(const std::string &Name) {
  auto It = std::find_if(
      MOutputSectionEntryDescList.begin(), MOutputSectionEntryDescList.end(),
      [Name](const OutputSectionEntry *O) { return O->name() == Name; });
  if (It == MOutputSectionEntryDescList.end())
    return nullptr;
  return *It;
}

bool SectionMap::moveOutputSection(OutputSectionEntry *Section,
                                   llvm::StringRef AnchorName,
                                   bool InsertAfter) {
  if (!Section)
    return false;
  auto SectionIt = std::find(MOutputSectionEntryDescList.begin(),
                             MOutputSectionEntryDescList.end(), Section);
  if (SectionIt == MOutputSectionEntryDescList.end())
    return false;
  auto AnchorIt = std::find_if(MOutputSectionEntryDescList.begin(),
                               MOutputSectionEntryDescList.end(),
                               [AnchorName](const OutputSectionEntry *O) {
                                 return O->name() == AnchorName;
                               });
  if (AnchorIt == MOutputSectionEntryDescList.end())
    return false;
  if (SectionIt == AnchorIt)
    return true;

  OutputSectionEntry *SectionPtr = *SectionIt;
  MOutputSectionEntryDescList.erase(SectionIt);
  AnchorIt = std::find_if(MOutputSectionEntryDescList.begin(),
                          MOutputSectionEntryDescList.end(),
                          [AnchorName](const OutputSectionEntry *O) {
                            return O->name() == AnchorName;
                          });
  if (AnchorIt == MOutputSectionEntryDescList.end())
    return false;
  if (InsertAfter)
    ++AnchorIt;
  MOutputSectionEntryDescList.insert(AnchorIt, SectionPtr);
  return true;
}

bool SectionMap::doesRuleMatchWithSection(const RuleContainer &R,
                                          const Section &S,
                                          bool DoNotUseRmName) const {
  InputFile *IF = S.getInputFile();
  ASSERT(IF != nullptr, "Section must always have a non-empty InputFile!");
  bool IsCommonSection = false;
  if (const CommonELFSection *CommonSection =
          llvm::dyn_cast<const CommonELFSection>(&S)) {
    IF = CommonSection->getOrigin();
    IsCommonSection = true;
  }
  if (S.getOldInputFile())
    IF = S.getOldInputFile();
  const std::string &InputFileName = IF->getInput()->getRuleMatchingPath();
  std::string SectName = S.name().str();
  uint64_t SectHash = S.sectionNameHash();
  if (!DoNotUseRmName) {
    ObjectFile *OF = llvm::dyn_cast<ObjectFile>(IF);
    const ELFSection *ESect = llvm::dyn_cast<const ELFSection>(&S);
    if (OF && ESect) {
      if (auto OptRmSectName = OF->getRuleMatchingSectName(ESect->getIndex())) {
        SectName = OptRmSectName.value();
        SectHash = llvm::hash_combine(SectName);
      }
    }
  }
  bool IsArchive = IF->isArchive() ||
                   llvm::dyn_cast<eld::ArchiveMemberInput>(IF->getInput());
  uint64_t InputFileHash = IF->getInput()->getRuleMatchingPathHash();
  uint64_t ArchiveMemNameHash = IF->getInput()->getArchiveMemberNameHash();
  return matched(R, IF, InputFileName, SectName, IsArchive,
                 IF->getInput()->getName(), SectHash, InputFileHash,
                 ArchiveMemNameHash, IsCommonSection);
}
