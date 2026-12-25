//===- PhdrsCmd.cpp--------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/PhdrsCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// PhdrsCmd
//===----------------------------------------------------------------------===//
PhdrsCmd::PhdrsCmd() : ScriptCommand(ScriptCommand::PHDRS) {}

void PhdrsCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "PHDRS\n{\n";

  for (const ScriptCommand *Command : getPhdrDescriptors()) {
    Outs << "\t";
    Command->dump(Outs);
  }
  Outs << "}\n";
}

void PhdrsCmd::pushBack(ScriptCommand *Command) { Commands.push_back(Command); }

eld::Expected<void> PhdrsCmd::activate(Module &CurModule,
                                       LinkerConfig &Config) {
  for (ScriptCommand *Command : getPhdrDescriptors()) {
    auto Result = Command->activateOnce(CurModule, Config);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Result);
  }
  return eld::Expected<void>();
}

void PhdrsCmd::dumpOnlyThis(llvm::raw_ostream &Outs) const { Outs << "PHDRS"; }
