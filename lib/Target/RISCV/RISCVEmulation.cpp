//===- RISCVEmulation.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "RISCV.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Target/ELFEmulation.h"
#include "llvm/ADT/StringSwitch.h"

using namespace llvm;

namespace eld {

static bool ELDEmulateRISCVELF(LinkerScript &Script, LinkerConfig &Config) {
  // RISCV is little endian for now.
  Config.getTargetOptions().setEndian(TargetOptions::Little);
  if (Config.getTargetOptions().getArch() == "riscv32")
    Config.getTargetOptions().setBitClass(32);

  if (Config.getTargetOptions().getArch() == "riscv64")
    Config.getTargetOptions().setBitClass(64);

  if (!ELDEmulateELF(Script, Config))
    return false;

  return true;
}

//===----------------------------------------------------------------------===//
// emulateRISCVLD - the help function to emulate RISCV ld
//===----------------------------------------------------------------------===//
bool emulateRISCVLD(LinkerScript &Script, LinkerConfig &Config) {
  return ELDEmulateRISCVELF(Script, Config);
}

} // namespace eld

//===----------------------------------------------------------------------===//
// RISCVEmulation
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeRISCVEmulation() {
  // Register the emulation
  eld::TargetRegistry::RegisterEmulation(eld::TheRISCV32Target,
                                         eld::emulateRISCVLD);
  eld::TargetRegistry::RegisterEmulation(eld::TheRISCV64Target,
                                         eld::emulateRISCVLD);
}
