//===- x86_64StandaloneInfo.h----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_X86_64_STANDALONE_INFO_H
#define ELD_TARGET_X86_64_STANDALONE_INFO_H
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/TargetOptions.h"
#include "x86_64Info.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

class x86_64StandaloneInfo : public x86_64Info {
public:
  x86_64StandaloneInfo(LinkerConfig &Config) : x86_64Info(Config) {}

  uint64_t startAddr(bool linkerScriptHasSectionsCmd, bool isDynExec,
                     bool loadPhdr) const override {
    if (linkerScriptHasSectionsCmd)
      return 0;

    if (getConfig().isNonPIEExecutable()) {
      return 0x400000;
    }
    return 0;
  }
  void initializeAttributes(InputBuilder &Builder) override {
    if (getConfig().isLinkPartial() || getConfig().isStaticLink())
      Builder.makeBStatic();
  }
};

} // namespace eld

#endif
