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

std::string x86_64Info::flagString(uint64_t flag) const { return "x86_64"; }

llvm::StringRef x86_64Info::getOutputMCPU() const {
  return m_Config.getTargetOptions().getTargetCPU();
}

//===----------------------------------------------------------------------===//
// x86_64Info
//===----------------------------------------------------------------------===//
x86_64Info::x86_64Info(LinkerConfig &Config) : TargetInfo(Config) {}

uint64_t x86_64Info::translateFlag(uint64_t Flag) const { return Flag; }

bool x86_64Info::isABIFlagSet(uint64_t inputFlag, uint32_t ABIFlag) const {
  return (inputFlag & ABIFlag) == ABIFlag;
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
uint64_t x86_64Info::flags() const { return OutputELFFlag; }

uint8_t x86_64Info::OSABI() const { return llvm::ELF::ELFOSABI_NONE; }

bool x86_64Info::InitializeDefaultMappings(Module &LinkModule) {
  LinkerScript &Script = LinkModule.getScript();
  // FIXME
  if (Script.linkerScriptHasSectionsCommand() || m_Config.isLinkPartial())
    return true;
  // These entries will take precedence over platform-independent ones defined
  // later in TargetInfo::InitializeDefaultMappings.
  if (m_Config.getOptions().hasNow() || m_Config.isStaticLink()) {
    Script.sectionMap().insert(".got.plt", ".got");
    Script.sectionMap().insert(".got", ".got");
  }
  TargetInfo::InitializeDefaultMappings(LinkModule);
  Script.sectionMap().insert(".sdata.1", ".sdata");
  Script.sectionMap().insert(".sdata.2", ".sdata");
  Script.sectionMap().insert(".sdata.4", ".sdata");
  Script.sectionMap().insert(".sdata.8", ".sdata");
  Script.sectionMap().insert(".sdata*", ".sdata");
  Script.sectionMap().insert(".sbss.1", ".sbss");
  Script.sectionMap().insert(".sbss.2", ".sbss");
  Script.sectionMap().insert(".sbss.4", ".sbss");
  Script.sectionMap().insert(".sbss.8", ".sbss");
  Script.sectionMap().insert(".sbss*", ".sbss");
  return true;
}
