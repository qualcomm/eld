//===- ScriptCommand.cpp---------------------------------------------------===//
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

//===- ScriptCommand.cpp --------------------------------------------------===//
//===----------------------------------------------------------------------===//
#include "eld/Script/ScriptCommand.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include <string>

using namespace eld;

//===----------------------------------------------------------------------===//
// ScriptCommand
//===----------------------------------------------------------------------===//

void ScriptCommand::dumpMap(llvm::raw_ostream &Ostream, bool Color,
                            bool UseNewLine, bool WithValues,
                            bool AddIndent) const {
  if (Color)
    Ostream.changeColor(llvm::raw_ostream::CYAN);
  dump(Ostream);
  if (UseNewLine)
    Ostream << "\n";
  if (Color)
    Ostream.resetColor();
}

eld::Expected<void> ScriptCommand::activateOnce(Module &Mod,
                                                LinkerConfig &Config) {
  if (isActivated())
    return eld::Expected<void>();
  eld::Expected<void> Result = activate(Mod, Config);
  if (!Result)
    return Result;
  Activated = true;
  return eld::Expected<void>();
}

uint32_t ScriptCommand::getDepth() const {
  uint32_t Depth = 0;
  const ScriptCommand *Parent = getParent();
  while (Parent != nullptr) {
    Parent = Parent->getParent();
    ++Depth;
  }
  return Depth;
}

void ScriptCommand::doIndent(llvm::raw_ostream &Outs) const {
  for (uint32_t Level = 0; Level < getDepth(); ++Level)
    Outs << "  ";
}

std::string ScriptCommand::getContext() const {
  return getInputFileInContext()->getInput()->decoratedPath();
}

std::string ScriptCommand::getContextWithLineNumber() const {
  return getContext() + (hasLineNumberInContext()
                             ? ":" + std::to_string(getLineNumberInContext())
                             : "");
}
