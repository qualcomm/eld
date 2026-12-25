//===- HexagonEmulation.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "Hexagon.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Target/ELFEmulation.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"

using namespace llvm;

namespace eld {

static bool ELDEmulateHexagonELF(LinkerScript &Script, LinkerConfig &Config) {
  // set up bitclass and endian
  Config.getTargetOptions().setEndian(TargetOptions::Little);
  Config.getTargetOptions().setBitClass(32);
  llvm::StringRef Emulation = Config.getOptions().getEmulation();
  if (!Emulation.empty()) {
    llvm::StringRef flag = llvm::StringSwitch<StringRef>(Emulation)
                               .Cases({"v68", "hexagonelf"}, "hexagonv68")
                               .Case("v69", "hexagonv69")
                               .Case("v71", "hexagonv71")
                               .Case("v71t", "hexagonv71t")
                               .Case("v73", "hexagonv73")
                               .Case("v75", "hexagonv75")
                               .Case("v77", "hexagonv77")
                               .Case("v79", "hexagonv79")
                               .Case("v81", "hexagonv81")
                               .Case("v83", "hexagonv83")
                               .Case("v85", "hexagonv85")
                               .Case("v87", "hexagonv87")
                               .Case("v89", "hexagonv89")
                               .Case("v91", "hexagonv91")
                               .Case("v93", "hexagonv93")
                               .Default("invalid");
    if (flag == "deprecated") {
      Config.raise(Diag::deprecated_emulation)
          << Config.getOptions().getEmulation();
      return false;
    }
    if (flag == "invalid") {
      Config.raise(Diag::fatal_unsupported_emulation)
          << Config.getOptions().getEmulation();
      return false;
    }
    TargetOptions &TargetOpts = Config.getTargetOptions();
    const std::string &CurTargetCPU = TargetOpts.getTargetCPU();
    // -m hexagonelf -mcpu hexagonvx should be allowed and
    // -mcpu should be given priority over hexagonelf.
    if (Emulation != "hexagonelf" ||
        (Emulation == "hexagonelf" && CurTargetCPU.empty()))
      Config.getTargetOptions().setTargetCPU(flag.str());
  }
  if (!ELDEmulateELF(Script, Config))
    return false;

  return true;
}

//===----------------------------------------------------------------------===//
// emulateHexagonLD - the help function to emulate Hexagon ld
//===----------------------------------------------------------------------===//
bool emulateHexagonLD(LinkerScript &Script, LinkerConfig &Config) {
  return ELDEmulateHexagonELF(Script, Config);
}

} // namespace eld

//===----------------------------------------------------------------------===//
// HexagonEmulation
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeHexagonEmulation() {
  // Register the emulation
  eld::TargetRegistry::RegisterEmulation(eld::TheHexagonTarget,
                                         eld::emulateHexagonLD);
}
