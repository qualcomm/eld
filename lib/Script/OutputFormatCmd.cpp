//===- OutputFormatCmd.cpp-------------------------------------------------===//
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

#include "eld/Script/OutputFormatCmd.h"
#include "llvm/Support/raw_ostream.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// OutputFormatCmd
//===----------------------------------------------------------------------===//
OutputFormatCmd::OutputFormatCmd(const std::string &Format)
    : ScriptCommand(ScriptCommand::OUTPUT_FORMAT), Formats{Format} {}

OutputFormatCmd::OutputFormatCmd(const std::string &DefaultFormat,
                                 const std::string &BigEndianFormat,
                                 const std::string &LittleEndianFormat)
    : ScriptCommand(ScriptCommand::OUTPUT_FORMAT),
      Formats{DefaultFormat, BigEndianFormat, LittleEndianFormat} {}

void OutputFormatCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "OUTPUT_FORMAT(";
  for (size_t Index = 0; Index < Formats.size(); ++Index) {
    if (Index != 0)
      Outs << ", ";
    Outs << "\"" << Formats[Index] << "\"";
  }
  Outs << ")\n";
}

eld::Expected<void> OutputFormatCmd::activate(Module &, LinkerConfig &) {
  return eld::Expected<void>();
}
