//===- TemplateInfo.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#include "TemplateInfo.h"
#include "eld/Config/Config.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// TemplateInfo
//===----------------------------------------------------------------------===//
TemplateInfo::TemplateInfo(LinkerConfig &Config) : TargetInfo(Config) {}

/// flags - the value of ElfXX_Ehdr::e_flags
uint64_t TemplateInfo::getELFFlags() const {
  // FIXME: Add proper code.
  return OutputFlag.value_or(0);
}

bool TemplateInfo::checkFlags(uint64_t Flags, const InputFile *, bool) {
  // Choose the default architecture from the input files, only if mcpu option
  // is not specified on the command line.
  if (!OutputFlag)
    OutputFlag = Flags;

  // FIXME: Check for compatibility about other versions.
  return true;
}
