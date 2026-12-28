//===- TargetRegistry.cpp--------------------------------------------------===//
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

//===- TargetRegistry.cpp -------------------------------------------------===//
//===----------------------------------------------------------------------===//
#include "eld/Support/TargetRegistry.h"

using namespace eld;

std::vector<Target *> eld::TargetRegistry::TargetList;

void TargetRegistry::RegisterTarget(Target &Target, llvm::StringRef Name,
                                    uint16_t Machine, bool Is64Bit) {
  Target.Name = Name;
  Target.Machine = Machine;
  Target.Is64bit = Is64Bit;
  TargetList.push_back(&Target);
}

const Target *TargetRegistry::lookupTarget(llvm::StringRef ArchName,
                                           llvm::Triple &Triple,
                                           std::string &Error) {
  const Target *Result = nullptr;
  for (const Target *Candidate : getTargets()) {
    if (ArchName == Candidate->getName()) {
      Result = Candidate;
      break;
    }
  }

  if (!Result) {
    Error = std::string("invalid target '") + ArchName.str() + "'.\n";
    return nullptr;
  }

  // Adjust the triple to match (if known), otherwise stick with the
  // module/host triple.
  llvm::Triple::ArchType Type = llvm::Triple::getArchTypeForLLVMName(ArchName);
  if (llvm::Triple::UnknownArch != Type)
    Triple.setArch(Type);
  return Result;
}

Target *TargetRegistry::findTarget(uint16_t Machine, bool Is64Bit) {
  for (Target *Candidate : getTargets()) {
    if (Candidate->Machine == Machine && Candidate->Is64bit == Is64Bit)
      return Candidate;
  }
  return nullptr;
}
