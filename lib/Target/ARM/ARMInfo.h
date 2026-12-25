//===- ARMInfo.h-----------------------------------------------------------===//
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
#ifndef TARGET_ARM_ARMINFO_H
#define TARGET_ARM_ARMINFO_H
#include "eld/Core/Module.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

class ARMInfo : public TargetInfo {
public:
  ARMInfo(LinkerConfig &Config) : TargetInfo(Config) {}

  uint32_t machine() const override { return llvm::ELF::EM_ARM; }

  std::string getMachineStr() const override { return "ARM"; }

  uint64_t defaultTextSegmentAddr() const { return 0x8000; }

  // ARM's max page size is 64KB
  // GCC uses 0x4 as segment alignment when linker script is used.
  uint64_t getABIPageSize(bool linkerScriptHasSectionsCommand) const override {
    return !linkerScriptHasSectionsCommand
               ? TargetInfo::getABIPageSize(linkerScriptHasSectionsCommand)
               : 0x4;
  }

  uint64_t getELFFlags() const override;

  /// Records the float ABI derived from Tag_ABI_VFP_args. These
  /// e_flags bits are an output property and are not inherited
  /// from input files.
  void setFloatABIFlag(uint64_t Flag) { FloatABIFlag = Flag; }

  uint64_t startAddr(bool linkerScriptHasSectionsCommand, bool isDynExec,
                     bool loadPhdr) const override {
    // When linker script presents, the start address is 0x0
    if (linkerScriptHasSectionsCommand)
      return 0;

    // Handle non-shared library executables & Linux.
    if (getConfig().isNonPIEExecutable() &&
        getConfig().getTargetOptions().getTriple().isOSLinux())
      return 0x08048000;

    // Everything that loads the program headers, returns 0 as the initial
    // start address.
    return 0x0;
  }

  bool needEhdr(Module &LinkModule, bool linkerScriptHasSectionsCmd,
                bool isPhdr) override {
    if (getConfig().getTargetOptions().getTriple().isOSLinux()) {
      if (linkerScriptHasSectionsCmd)
        return false;
      return true;
    }
    ELFSection *eh_frame_sect =
        LinkModule.getScript().getSectionMap().find(".eh_frame");
    if (eh_frame_sect && eh_frame_sect->getSize())
      return true;
    return false;
  }

  bool InitializeDefaultMappings(Module &LinkModule) override;

  bool isAndroid() const {
    return (getConfig().getTargetOptions().getTriple().isAndroid());
  }

  std::string flagString(uint64_t flag) const override;

  bool checkFlags(uint64_t Flag, const InputFile *I, bool) override;

private:
  std::optional<uint64_t> OutputFlags;
  uint64_t FloatABIFlag = llvm::ELF::EF_ARM_ABI_FLOAT_SOFT;
};

} // namespace eld

#endif
