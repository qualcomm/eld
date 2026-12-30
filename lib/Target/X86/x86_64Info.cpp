//===- x86_64Info.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#include "x86_64Info.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

std::string x86_64Info::flagString(uint64_t Flag) const { return "x86_64"; }

llvm::StringRef x86_64Info::getOutputMCPU() const {
  return getConfig().getTargetOptions().getTargetCPU();
}

//===----------------------------------------------------------------------===//
// x86_64Info
//===----------------------------------------------------------------------===//
x86_64Info::x86_64Info(LinkerConfig &Config) : TargetInfo(Config) {}

uint64_t x86_64Info::translateFlag(uint64_t Flag) const { return Flag; }

bool x86_64Info::isABIFlagSet(uint64_t InputFlag, uint32_t ABIFlag) const {
  return (InputFlag & ABIFlag) == ABIFlag;
}

bool x86_64Info::checkFlags(uint64_t Flag, const InputFile *Input, bool) {
  // Choose the default architecture from the input files, only if mcpu option
  // is not specified on the command line.
  if (!OutputELFFlag) {
    OutputELFFlag = Flag;
  }

  // FIXME: Check for compatibility about other versions.
  if (OutputELFFlag < (int64_t)Flag)
    OutputELFFlag = Flag;

  return true;
}

/// flags - the value of ElfXX_Ehdr::e_flags
uint64_t x86_64Info::getELFFlags() const { return OutputELFFlag; }

uint8_t x86_64Info::OSABI() const { return llvm::ELF::ELFOSABI_NONE; }

bool x86_64Info::InitializeDefaultMappings(Module &LinkModule) {
  LinkerScript &Script = LinkModule.getScript();
  // FIXME
  if (Script.getLinkerScriptHasSectionsCommand() || getConfig().isLinkPartial())
    return true;
  // These entries will take precedence over platform-independent ones defined
  // later in TargetInfo::InitializeDefaultMappings.
  if (getConfig().getOptions().hasNow() || getConfig().isStaticLink()) {
    Script.getSectionMap().insert(".got.plt", ".got");
    Script.getSectionMap().insert(".got", ".got");
  }
  TargetInfo::InitializeDefaultMappings(LinkModule);
  Script.getSectionMap().insert(".sdata.1", ".sdata");
  Script.getSectionMap().insert(".sdata.2", ".sdata");
  Script.getSectionMap().insert(".sdata.4", ".sdata");
  Script.getSectionMap().insert(".sdata.8", ".sdata");
  Script.getSectionMap().insert(".sdata*", ".sdata");
  Script.getSectionMap().insert(".sbss.1", ".sbss");
  Script.getSectionMap().insert(".sbss.2", ".sbss");
  Script.getSectionMap().insert(".sbss.4", ".sbss");
  Script.getSectionMap().insert(".sbss.8", ".sbss");
  Script.getSectionMap().insert(".sbss*", ".sbss");
  return true;
}
