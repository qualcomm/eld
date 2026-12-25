//===- ARMEmulation.cpp----------------------------------------------------===//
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
#include "ARM.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Target/ELFEmulation.h"

namespace eld {

static bool ELDEmulateARMELF(LinkerScript &Script, LinkerConfig &Config) {
  // set up bitclass and endian
  Config.getTargetOptions().setEndian(TargetOptions::Little);
  Config.getTargetOptions().setBitClass(32);

  return (ELDEmulateELF(Script, Config));
}

//===----------------------------------------------------------------------===//
// emulateARMLD - the help function to emulate ARM ld
//===----------------------------------------------------------------------===//
bool emulateARMLD(LinkerScript &Script, LinkerConfig &Config) {
  return ELDEmulateARMELF(Script, Config);
}

} // namespace eld

//===----------------------------------------------------------------------===//
// ARMEmulation
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeARMEmulation() {
  // Register the emulation
  eld::TargetRegistry::RegisterEmulation(eld::TheARMTarget, eld::emulateARMLD);
}
