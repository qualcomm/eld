//===- JustSymbolsAction.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Input/JustSymbolsAction.h"
#include "eld/Config/LinkerConfig.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// JustSymbolsAction
//===----------------------------------------------------------------------===//
JustSymbolsAction::JustSymbolsAction(const std::string &FileName,
                                     DiagnosticPrinter *Printer)
    : InputFileAction(FileName, InputAction::JustSymbols, Printer) {}

bool JustSymbolsAction::activate(InputBuilder &Builder,
                                 const LinkerConfig &Config) {
  InputFileAction::activate(Builder, Config);
  Input *SymbolsInput = getInput();
  SymbolsInput->getAttribute().setJustSymbols();
  Config.raise(Diag::verbose_using_just_symbols) << SymbolsInput->getFileName();
  return true;
}
