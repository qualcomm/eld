//===- RISCVInfo.h---------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_RISCV_GNU_INFO_H
#define ELD_TARGET_RISCV_GNU_INFO_H
#include "eld/Config/TargetOptions.h"
#include "eld/Core/Module.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

class RISCVInfo : public TargetInfo {
public:
  RISCVInfo(LinkerConfig &Config);

  uint32_t machine() const override { return llvm::ELF::EM_RISCV; }

  std::string getMachineStr() const override { return "RISC-V"; }

  /// flags - the value of ElfXX_Ehdr::e_flags
  uint64_t getELFFlags() const override {
    return OutputELFFlag ? *OutputELFFlag : 0;
  }

  uint8_t OSABI() const override;

  bool checkFlags(uint64_t Flag, const InputFile *Input,
                  bool HasExecutableSections) override;

  std::string flagString(uint64_t ELFFlag) const override;

  bool needEhdr(Module &LinkModule, bool LinkerScriptHasSectionsCmd,
                bool IsPhdr) override {
    if (LinkModule.getScript().getLinkerScriptHasSectionsCommand())
      return false;
    return true;
  }

  bool processNoteGNUSTACK() override { return false; }

  llvm::StringRef getOutputMCPU() const override;

  bool InitializeDefaultMappings(Module &LinkModule) override;

  bool isCompatible(uint64_t ELFFlag, const std::string &File) const;

  bool recordEFlag(InputFile *, uint32_t Flag);

private:
  bool isABIFlagSet(uint64_t InputFlag, uint32_t ABIFlag) const;

private:
  uint64_t translateFlag(uint64_t ELFFlag) const;
  std::optional<uint64_t> OutputELFFlag;
  llvm::DenseMap<const InputFile *, uint64_t> InputFlags;
};

} // namespace eld

#endif
