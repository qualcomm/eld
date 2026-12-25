//===- EntryCmd.cpp--------------------------------------------------------===//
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

#include "eld/Script/EntryCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// EntryCmd
//===----------------------------------------------------------------------===//
EntryCmd::EntryCmd(const std::string &PEntry)
    : ScriptCommand(ScriptCommand::ENTRY), EntrySymbol(PEntry) {}



void EntryCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "ENTRY(" << EntrySymbol << ")";
  Outs << " # " << getContextWithLineNumber();
  Outs << "\n";
}

eld::Expected<void> EntryCmd::activate(Module &CurModule,
                                       LinkerConfig &Config) {
  if ((!EntrySymbol.empty()) && (!(Config.getOptions().hasEntry())))
    Config.getOptions().setEntry(EntrySymbol);
  return eld::Expected<void>();
}
