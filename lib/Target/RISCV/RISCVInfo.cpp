//===- RISCVInfo.cpp-------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "RISCVInfo.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

std::string RISCVInfo::flagString(uint64_t flag) const {
#define INTOEFLAGSTR(ns, enum, str)                                            \
  if ((flag & ns::enum) == ns::enum) {                                         \
    if (!flagStr.empty())                                                      \
      flagStr += "|";                                                          \
    flagStr += str;                                                            \
  }
  std::string flagStr;
  INTOEFLAGSTR(llvm::ELF, EF_RISCV_RVC, "RVC");
  INTOEFLAGSTR(llvm::ELF, EF_RISCV_FLOAT_ABI_SINGLE, "FloatABISingle");
  INTOEFLAGSTR(llvm::ELF, EF_RISCV_FLOAT_ABI_DOUBLE, "FloatABIDouble");
  INTOEFLAGSTR(llvm::ELF, EF_RISCV_FLOAT_ABI_QUAD, "FloatABIQuad");
  INTOEFLAGSTR(llvm::ELF, EF_RISCV_RVE, "RVE");
  return flagStr;
}

llvm::StringRef RISCVInfo::getOutputMCPU() const {
  return m_Config.getTargetOptions().getTargetCPU();
}

//===----------------------------------------------------------------------===//
// RISCVInfo
//===----------------------------------------------------------------------===//
RISCVInfo::RISCVInfo(LinkerConfig &Config) : TargetInfo(Config) {}

uint64_t RISCVInfo::translateFlag(uint64_t Flag) const { return Flag; }

bool RISCVInfo::isABIFlagSet(uint64_t inputFlag, uint32_t ABIFlag) const {
  if ((inputFlag & ABIFlag) == ABIFlag)
    return true;
  return false;
}

bool RISCVInfo::isCompatible(uint64_t Flag, const std::string &File) const {
  bool WarnMismatch = m_Config.getOptions().warnMismatch();
  bool Result = true;
  assert(OutputELFFlag);
  if (isABIFlagSet(Flag, llvm::ELF::EF_RISCV_FLOAT_ABI_SOFT) ^
      isABIFlagSet(*OutputELFFlag, llvm::ELF::EF_RISCV_FLOAT_ABI_SOFT)) {
    m_Config.raise(Diag::incompatible_architecture_versions)
        << flagString(Flag) << File << flagString(*OutputELFFlag);
    Result = !WarnMismatch;
  }
  if (isABIFlagSet(Flag, llvm::ELF::EF_RISCV_FLOAT_ABI_SINGLE) ^
      isABIFlagSet(*OutputELFFlag, llvm::ELF::EF_RISCV_FLOAT_ABI_SINGLE)) {
    m_Config.raise(Diag::incompatible_architecture_versions)
        << flagString(Flag) << File << flagString(*OutputELFFlag);
    Result = !WarnMismatch;
  }
  if (isABIFlagSet(Flag, llvm::ELF::EF_RISCV_FLOAT_ABI_DOUBLE) ^
      isABIFlagSet(*OutputELFFlag, llvm::ELF::EF_RISCV_FLOAT_ABI_DOUBLE)) {
    m_Config.raise(Diag::incompatible_architecture_versions)
        << flagString(Flag) << File << flagString(*OutputELFFlag);
    Result = !WarnMismatch;
  }
  if (isABIFlagSet(Flag, llvm::ELF::EF_RISCV_FLOAT_ABI_QUAD) ^
      isABIFlagSet(*OutputELFFlag, llvm::ELF::EF_RISCV_FLOAT_ABI_QUAD)) {
    m_Config.raise(Diag::incompatible_architecture_versions)
        << flagString(Flag) << File << flagString(*OutputELFFlag);
    Result = !WarnMismatch;
  }
  if ((Flag & llvm::ELF::EF_RISCV_RVE) ^
      (*OutputELFFlag & llvm::ELF::EF_RISCV_RVE)) {
    m_Config.raise(Diag::incompatible_architecture_versions)
        << flagString(Flag) << File << flagString(*OutputELFFlag);
    Result = !WarnMismatch;
  }

  return Result;
}

bool RISCVInfo::checkFlags(uint64_t flag, const InputFile *Input,
                           bool hasExecutableSections) {
  // If flag is empty and no executable sections found in the ELF file
  // skip checking for compatibility.
  if (!flag && !hasExecutableSections)
    return true;

  if (!OutputELFFlag)
    OutputELFFlag = flag;

  if (!isCompatible(flag, Input->getInput()->decoratedPath()))
    return false;

  *OutputELFFlag |= flag;

  InputFlags[Input] = flag;

  return true;
}

uint8_t RISCVInfo::OSABI() const { return llvm::ELF::ELFOSABI_NONE; }

bool RISCVInfo::InitializeDefaultMappings(Module &LinkModule) {
  LinkerScript &Script = LinkModule.getScript();

  if (Script.linkerScriptHasSectionsCommand() || m_Config.isLinkPartial())
    return true;
  // These entries will take precedence over platform-independent ones defined
  // later in TargetInfo::InitializeDefaultMappings.
  if (m_Config.getOptions().hasNow() || m_Config.isStaticLink()) {
    Script.sectionMap().insert(".got", ".got");
    Script.sectionMap().insert(".got.plt", ".got");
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
