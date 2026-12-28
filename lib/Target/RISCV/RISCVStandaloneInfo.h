//===- RISCVStandaloneInfo.h-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_RISCV_STANDALONE_INFO_H
#define ELD_TARGET_RISCV_STANDALONE_INFO_H
#include "RISCVInfo.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/TargetOptions.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

class RISCVStandaloneInfo : public RISCVInfo {
public:
  RISCVStandaloneInfo(LinkerConfig &Config) : RISCVInfo(Config) {}

  uint64_t startAddr(bool LinkerScriptHasSectionsCmd, bool IsDynExec,
                     bool LoadPhdr) const override {
    // When the linker script is present, the start address is 0x0
    if (LinkerScriptHasSectionsCmd)
      return 0x0;

    // Shared libraries have a load address that begins at 0.
    if (getConfig().isSharedLibraryOrPIE())
      return 0;

    // 64-bit dynamic executables also needs starting address
    // as non zero
    if (getConfig().getTargetOptions().is64Bits())
      return 0x400000;
    // 32-bit
    if (!IsDynExec)
      return 0x8048000;

    return 0x0;
  }
};

} // namespace eld

#endif
