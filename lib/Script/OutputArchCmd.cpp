//===- OutputArchCmd.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/OutputArchCmd.h"
#include "llvm/Support/raw_ostream.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// OutputArchCmd
//===----------------------------------------------------------------------===//
OutputArchCmd::OutputArchCmd(const std::string &Architecture)
    : ScriptCommand(ScriptCommand::OUTPUT_ARCH), Architecture(Architecture) {}

void OutputArchCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "OUTPUT_ARCH(" << Architecture << ")\n";
}

eld::Expected<void> OutputArchCmd::activate(Module &, LinkerConfig &) {
  return eld::Expected<void>();
}
