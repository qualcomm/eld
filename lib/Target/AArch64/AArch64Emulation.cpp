//===- AArch64Emulation.cpp------------------------------------------------===//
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

#include "AArch64.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Target/ELFEmulation.h"

namespace eld {

static bool ELDEmulateAArch64ELF(LinkerScript &Script, LinkerConfig &Config) {
  // set up bitclass and endian
  Config.getTargetOptions().setEndian(TargetOptions::Little);
  Config.getTargetOptions().setBitClass(64);

  return (ELDEmulateELF(Script, Config));
}

//===----------------------------------------------------------------------===//
// emulateAArch64LD - the help function to emulate AArch64 ld
//===----------------------------------------------------------------------===//
bool emulateAArch64LD(LinkerScript &Script, LinkerConfig &Config) {
  return ELDEmulateAArch64ELF(Script, Config);
}

} // namespace eld

//===----------------------------------------------------------------------===//
// AArch64Emulation
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeAArch64Emulation() {
  // Register the emulation
  eld::TargetRegistry::RegisterEmulation(eld::TheAArch64Target,
                                         eld::emulateAArch64LD);
}
