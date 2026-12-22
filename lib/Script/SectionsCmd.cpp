//===- SectionsCmd.cpp-----------------------------------------------------===//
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
#include "eld/Script/SectionsCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Script/Assignment.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/Support/Casting.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// SectionsCmd
//===----------------------------------------------------------------------===//
SectionsCmd::SectionsCmd() : ScriptCommand(ScriptCommand::SECTIONS) {}

void SectionsCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "SECTIONS\n{\n";

  for (auto *Elem : commands()) {
    switch (Elem->getKind()) {
    case ScriptCommand::ENTRY:
    case ScriptCommand::ASSIGNMENT:
    case ScriptCommand::OUTPUT_SECT_DESC:
    case ScriptCommand::ASSERT:
      Outs << "\t";
      Elem->dump(Outs);
      break;
    case ScriptCommand::INCLUDE:
    case ScriptCommand::ENTER_SCOPE:
    case ScriptCommand::EXIT_SCOPE:
      break;
    default:
      assert(0);
      break;
    }
  }

  Outs << "}\n";
}

void SectionsCmd::dumpOnlyThis(llvm::raw_ostream &Outs) const {
  Outs << "SECTIONS";
}

void SectionsCmd::pushBack(ScriptCommand *PCommand) {
  switch (PCommand->getKind()) {
  case ScriptCommand::ENTRY:
  case ScriptCommand::ENTER_SCOPE:
  case ScriptCommand::EXIT_SCOPE:
  case ScriptCommand::ASSIGNMENT:
  case ScriptCommand::OUTPUT_SECT_DESC:
  case ScriptCommand::ASSERT:
  case ScriptCommand::INCLUDE:
    ThisSectionCommands.push_back(PCommand);
    break;
  default:
    break;
  }
}

eld::Expected<void> SectionsCmd::activate(Module &CurModule,
                                          LinkerConfig &Config) {
  CurModule.getScript().setSeenSectionsForAssignmentLevels();
  // Assignment between output sections
  SectionCommands Assignments;

  for (auto *Cmd : commands()) {
    switch (Cmd->getKind()) {
    case ScriptCommand::ENTRY:
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Cmd->activateOnce(CurModule, Config));
      break;
    case ScriptCommand::ASSIGNMENT:
      Assignments.push_back(Cmd);
      break;
    case ScriptCommand::ASSERT:
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Cmd->activateOnce(CurModule, Config));
      break;
    case ScriptCommand::OUTPUT_SECT_DESC: {
      if (!Assignments.empty()) {
        for (auto *Assign : Assignments)
          ELDEXP_RETURN_DIAGENTRY_IF_ERROR(
              Assign->activateOnce(CurModule, Config));
        Assignments.clear();
      }
      eld::Expected<void> E = Cmd->activateOnce(CurModule, Config);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
      break;
    }
    case ScriptCommand::INCLUDE:
    case ScriptCommand::ENTER_SCOPE:
    case ScriptCommand::EXIT_SCOPE:
      break;
    default:
      assert(0);
      break;
    }
  }
  if (!Assignments.empty()) {
    for (auto *Assign : Assignments) {
      eld::Expected<void> E = Assign->activateOnce(CurModule, Config);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
    }
    Assignments.clear();
  }
  return eld::Expected<void>();
}
