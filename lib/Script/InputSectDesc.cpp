//===- InputSectDesc.cpp---------------------------------------------------===//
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

//===- InputSectDesc.cpp --------------------------------------------------===//
//===----------------------------------------------------------------------===//
#include "eld/Script/InputSectDesc.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Script/OutputSectData.h"
#include "eld/Script/ScriptCommand.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/Compiler.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// InputSectDesc
//===----------------------------------------------------------------------===//
InputSectDesc::InputSectDesc(uint32_t ID, Policy PPolicy, const Spec &PSpec,
                             OutputSectDesc &POutputDesc)
    : InputSectDesc(ScriptCommand::Kind::INPUT_SECT_DESC, ID, PPolicy, PSpec,
                    POutputDesc) {}

InputSectDesc::InputSectDesc(ScriptCommand::Kind Kind, uint32_t ID,
                             Policy Policy, const Spec &Spec,
                             OutputSectDesc &OutputDesc)
    : ScriptCommand(Kind), ThisRuleContainer(nullptr), InputSpecPolicy(Policy),
      InputSpec(Spec), OutputSectionDescription(OutputDesc), ID(ID) {}

void InputSectDesc::dump(llvm::raw_ostream &Outs) const { dumpMap(Outs); }

void InputSectDesc::dumpSpec(llvm::raw_ostream &Outs) const {
  if (InputSpec.hasFile()) {
    if (InputSpec.getFilePattern().getSortPolicy() ==
        WildcardPattern::SORT_BY_NAME)
      Outs << "SORT (";
    if (InputSpec.isNonArchiveFile() && InputSpec.getFilePattern().isQuoted())
      Outs << "\":" << InputSpec.getFilePattern().getName() << "\"";
    else {
      if (InputSpec.isNonArchiveFile())
        Outs << ":";
      if (!InputSpec.getFilePattern().getName().empty())
        Outs << InputSpec.getFilePattern().getDecoratedName();
    }
    if (InputSpec.isArchive())
      Outs << ":";
    if (InputSpec.isArchive() && InputSpec.hasArchiveMember())
      Outs << InputSpec.getArchiveMemberPattern().getDecoratedName();
  }

  if (!InputSpec.hasSections()) {
    if (InputSpec.hasFile()) {
      if (InputSpec.getFilePattern().getSortPolicy() ==
          WildcardPattern::SORT_BY_NAME)
        Outs << ")";
    }
    return;
  }

  Outs << "(";

  if (InputSpec.hasSections()) {
    bool IsFirst = true;
    for (auto *Elem : InputSpec.getSectionPatterns().getTokenRange()) {
      assert(Elem->getKind() == StrToken::Wildcard);
      WildcardPattern *Wildcard = llvm::cast<WildcardPattern>(Elem);

      switch (Wildcard->getSortPolicy()) {
      case WildcardPattern::SORT_BY_NAME:
        Outs << " SORT_BY_NAME(";
        break;
      case WildcardPattern::SORT_BY_INIT_PRIORITY:
        Outs << " SORT_BY_INIT_PRIORITY(";
        break;
      case WildcardPattern::SORT_BY_ALIGNMENT:
        Outs << " SORT_BY_ALIGNMENT(";
        break;
      case WildcardPattern::SORT_BY_NAME_ALIGNMENT:
        Outs << " SORT_BY_NAME_ALIGNMENT(";
        break;
      case WildcardPattern::SORT_BY_ALIGNMENT_NAME:
        Outs << " SORT_BY_ALIGNMENT_NAME(";
        break;
      default:
        break;
      }

      if (Wildcard->getExcludeFiles()) {
        const ExcludeFiles *List = Wildcard->getExcludeFiles();
        Outs << " EXCLUDE_FILE (";
        for (auto *ListIt : List->getPatternRange()) {
          if (ListIt->isArchive())
            Outs << ListIt->getArchivePattern()->getDecoratedName() << ":";
          if (!(ListIt->isFileInArchive()))
            Outs << " ";
          if (ListIt->isNonArchiveFile())
            Outs << ":";
          if (ListIt->isFile())
            Outs << ListIt->getFilePattern()->getDecoratedName() << " ";
        }
        Outs << ")";
      }

      if (IsFirst) {
        Outs << Wildcard->getDecoratedName();
        IsFirst = false;
      } else {
        Outs << " ";
        Outs << Wildcard->getDecoratedName();
      }
      if ((Wildcard->getSortPolicy() != WildcardPattern::SORT_NONE) &&
          (Wildcard->getSortPolicy() != WildcardPattern::EXCLUDE))
        Outs << ")";
    }
  }
  Outs << ")";
  if (InputSpec.hasFile()) {
    if (InputSpec.getFilePattern().getSortPolicy() ==
        WildcardPattern::SORT_BY_NAME)
      Outs << ")";
  }
}

void InputSectDesc::dumpMap(llvm::raw_ostream &Outs, bool UseColor,
                            bool UseNewLine, bool WithValues,
                            bool AddIndent) const {
  if (UseColor)
    Outs.changeColor(llvm::raw_ostream::BLUE);
  // FIXME: Remove this code duplication.
  if (InputSpec.hasExcludeFiles()) {
    const ExcludeFiles *EF = InputSpec.getExcludeFiles();
    Outs << "EXCLUDE_FILE (";
    for (auto *It : EF->getPatternRange()) {
      if (It->isArchive())
        Outs << It->getArchivePattern()->getDecoratedName() << ":";
      if (!(It->isFileInArchive()))
        Outs << " ";
      if (It->isNonArchiveFile())
        Outs << ":";
      if (It->isFile())
        Outs << It->getFilePattern()->getDecoratedName() << " ";
    }
    Outs << ") ";
  }

  if (InputSpecPolicy == Fixed)
    Outs << "DONTMOVE (";

  if (InputSpecPolicy == Keep)
    Outs << "KEEP (";

  if (InputSpecPolicy == KeepFixed)
    Outs << "KEEP_DONTMOVE (";

  dumpSpec(Outs);

  if (InputSpecPolicy == Keep || InputSpecPolicy == KeepFixed ||
      InputSpecPolicy == Fixed)
    Outs << ")";

  Outs << " #Rule " << ID;

  if (hasInputFileInContext())
    Outs << ", " << getContext();

  if (isSpecial())
    Outs << " (Implicit rule inserted by Linker)";

  if (UseNewLine)
    Outs << "\n";

  if (UseColor)
    Outs.resetColor();
}

void InputSectDesc::dumpOnlyThis(llvm::raw_ostream &Outs) const {
  doIndent(Outs);

  // FIXME: Remove this code duplication.
  if (InputSpec.hasExcludeFiles()) {
    const ExcludeFiles *EF = InputSpec.getExcludeFiles();
    Outs << "EXCLUDE_FILE (";
    for (auto *It : EF->getPatternRange()) {
      if (It->isArchive())
        Outs << It->getArchivePattern()->getDecoratedName() << ":";
      if (!(It->isFileInArchive()))
        Outs << " ";
      if (It->isNonArchiveFile())
        Outs << ":";
      if (It->isFile())
        Outs << It->getFilePattern()->getDecoratedName() << " ";
    }
    Outs << ") ";
  }

  if (InputSpecPolicy == Fixed)
    Outs << "DONTMOVE(";

  if (InputSpecPolicy == Keep)
    Outs << "KEEP(";

  if (InputSpecPolicy == KeepFixed)
    Outs << "KEEP_DONTMOVE(";

  dumpSpec(Outs);

  if (InputSpecPolicy == Keep || InputSpecPolicy == KeepFixed ||
      InputSpecPolicy == Fixed)
    Outs << ")";

  Outs << "\n";
}

eld::Expected<void> InputSectDesc::activate(Module &CurModule,
                                            LinkerConfig &Config) {
  std::pair<SectionMap::mapping, bool> Mapping =
      CurModule.getScript().getSectionMap().insert(*this,
                                                   OutputSectionDescription);
  this->ThisRuleContainer = Mapping.first.second;
  llvm::raw_string_ostream RuleSS(RuleText);
  dumpMap(RuleSS, false, false, false, false);
  auto *OutSectionEntry =
      this->ThisRuleContainer->getSection()->getOutputSection();
  Hash = llvm::hash_combine(OutSectionEntry->getName(), RuleText,
                            OutSectionEntry->getSection()->getIndex());
  ThisRuleContainer->setRuleHash(Hash);
  return eld::Expected<void>();
}
