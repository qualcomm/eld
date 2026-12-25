//===- TargetInfo.h--------------------------------------------------------===//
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

#ifndef ELD_TARGET_TARGETINFO_H
#define ELD_TARGET_TARGETINFO_H
#include "eld/Config/LinkerConfig.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/TargetParser/Triple.h"

namespace eld {

class Module;
class InputFile;
class Relocation;

/** \class TargetInfo
 *  \brief TargetInfo records ELF-dependent and target-dependnet data fields
 */
class TargetInfo {
public:
  struct TargetRelocationType {
    Relocation::Type CopyRelocType;
  };

  TargetInfo(LinkerConfig &Config);

  virtual ~TargetInfo() = default;

  virtual void initializeAttributes(InputBuilder &builder) { return; }

  virtual bool InitializeDefaultMappings(Module &LinkModule);

  /// ELFVersion - the value of e_ident[EI_VERSION]
  virtual uint8_t ELFVersion() const { return llvm::ELF::EV_CURRENT; }

  /// The return value of machine() it the same as e_machine in the ELF header
  virtual uint32_t machine() const = 0;

  // Return the string representation of the machine.
  virtual std::string getMachineStr() const = 0;

  /// OSABI - the value of e_ident[EI_OSABI]
  virtual uint8_t OSABI() const;

  /// ABIVersion - the value of e_ident[EI_ABIVRESION]
  virtual uint8_t ABIVersion() const { return 0x0; }

  virtual uint64_t startAddr(bool linkerScriptHasSectionsCommand,
                             bool isDynExec, bool loadPhdr) const = 0;

  virtual bool checkFlags(uint64_t Flags, const InputFile *Input, bool);

  /// flags - the value of ElfXX_Ehdr::e_flags
  virtual uint64_t getELFFlags() const = 0;

  virtual std::string flagString(uint64_t Flags) const;

  /// entry - the symbol name of the entry point
  virtual const char *entry() const { return "_start"; }

  /// dyld - the name of the default dynamic linker
  /// target may override this function if needed.
  /// @ref gnu ld, bfd/elf32-i386.c:521
  virtual const char *getDyld() const { return "/usr/lib/libc.so.1"; }

  /// getCommonPageSize - the common page size of the target machine, and we set
  /// it to 4K here. If target favors the different size, please override this
  virtual uint64_t getCommonPageSize() const { return 0x1000; }

  /// getABIPageSize - the ABI page size of the target machine, set to 4K
  /// here. If target favors the different size, please override this function
  virtual uint64_t getABIPageSize(bool linkerScriptHasSectionsCommand) const {
    return 0x1000;
  }

  /// needEhdr - load ELF header into memory
  virtual bool needEhdr(Module &, bool linkerScriptHasSectionsCommand,
                        bool isPhdr) {
    return isPhdr & false;
  }

  /// processNoteGNUSTACK - target will output any GNUSTACK segment based
  /// on .note.GNU-stack or not
  virtual bool processNoteGNUSTACK() {
    return !getConfig().getOptions().getNoGnuStack();
  }

  virtual llvm::StringRef getOutputMCPU() const;

  virtual bool initialize() { return true; }

  uint8_t ELFClass() const;

  void setOSABI(const InputFile &I, const uint8_t OSAbi);

  TargetRelocationType getTargetRelocationType() const;

protected:
  LinkerConfig &getConfig() const { return LinkConfig; }

  LinkerConfig &LinkConfig;
  std::optional<uint8_t> OSAbi;

private:
  TargetRelocationType relocType;
};

} // namespace eld

#endif
