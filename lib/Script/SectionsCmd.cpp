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

  for (const ScriptCommand *Command : getCommands()) {
    switch (Command->getKind()) {
    case ScriptCommand::ENTRY:
    case ScriptCommand::ASSIGNMENT:
    case ScriptCommand::OUTPUT_SECT_DESC:
    case ScriptCommand::ASSERT:
      Outs << "\t";
      Command->dump(Outs);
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

void SectionsCmd::pushBack(ScriptCommand *Command) {
  switch (Command->getKind()) {
  case ScriptCommand::ENTRY:
  case ScriptCommand::ENTER_SCOPE:
  case ScriptCommand::EXIT_SCOPE:
  case ScriptCommand::ASSIGNMENT:
  case ScriptCommand::OUTPUT_SECT_DESC:
  case ScriptCommand::ASSERT:
  case ScriptCommand::INCLUDE:
    Commands.push_back(Command);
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

  for (ScriptCommand *Cmd : getCommands()) {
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
      auto Result = Cmd->activateOnce(CurModule, Config);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Result);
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
      auto Result = Assign->activateOnce(CurModule, Config);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Result);
    }
    Assignments.clear();
  }
  return eld::Expected<void>();
}
