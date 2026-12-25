//===- x86_64Emulation.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Target/ELFEmulation.h"
#include "llvm/ADT/StringSwitch.h"

using namespace llvm;

namespace eld {

static bool ELDEmulatex86_64ELF(LinkerScript &Script, LinkerConfig &Config) {
  // Set Endianness and BitClass(32/64).
  Config.getTargetOptions().setEndian(TargetOptions::Little);
  Config.getTargetOptions().setBitClass(64);

  if (!ELDEmulateELF(Script, Config))
    return false;

  return true;
}

//===----------------------------------------------------------------------===//
// emulatex86_64LD - the help function to emulate x86_64 ld
//===----------------------------------------------------------------------===//
bool emulatex86_64LD(LinkerScript &Script, LinkerConfig &Config) {
  return ELDEmulatex86_64ELF(Script, Config);
}

} // namespace eld
