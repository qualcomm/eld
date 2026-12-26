//===- AArch64Relocator.h--------------------------------------------------===//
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

//===-  AArch64Relocator.h ------------------------------------------------===//
//===----------------------------------------------------------------------===//
#ifndef TARGET_AARCH64_AARCH64RELOCATOR_H
#define TARGET_AARCH64_AARCH64RELOCATOR_H

#include "AArch64LDBackend.h"
#include "eld/Fragment/GOT.h"
#include "eld/Target/Relocator.h"
#include <mutex>

namespace eld {
// FIXME: llvm::ELF doesn't define AArch64 dynamic relocation types
enum {
  // static relocations
  R_AARCH64_ADR_PREL_PG_HI21_NC = 0x114,
  // dynamic rlocations
  R_AARCH64_COPY = 1024,
  R_AARCH64_GLOB_DAT = 1025,
  R_AARCH64_JUMP_SLOT = 1026,
  R_AARCH64_RELATIVE = 1027,
  R_AARCH64_TLS_DTPREL64 = 1028,
  R_AARCH64_TLS_DTPMOD64 = 1029,
  R_AARCH64_TLS_TPREL64 = 1030,
  R_AARCH64_TLSDESC = 1031,
  R_AARCH64_IRELATIVE = 1032,
  R_AARCH64_COPY_INSN = 1033
};

/** \class AArch64Relocator
 *  \brief AArch64Relocator creates and destroys the AArch64 relocations.
 *
 */
class AArch64Relocator : public Relocator {
public:
  AArch64Relocator(AArch64LDBackend &Parent, LinkerConfig &Config,
                   Module &Module);

  Result applyRelocation(Relocation &Relocation) override;

  AArch64LDBackend &getTarget() override { return TargetBackend; }

  const AArch64LDBackend &getTarget() const override { return TargetBackend; }

  const char *getName(Relocation::Type Type) const override;

  uint32_t getNumRelocs() const override;

  Size getSize(Relocation::Type Type) const override;

  bool isTLSDescStatic(Relocation &Reloc) const;

  // Handle partial linking
  void partialScanRelocation(Relocation &Reloc,
                             const ELFSection &SourceSection) override;

protected:
  bool isRelocSupported(const Relocation &Reloc) const override;

  /// An authenticated relocation is not valid in a non-alloc section.
  void scanNonAllocReloc(Relocation &Reloc, ELFSection &Section) override;

  void scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                              ELFSection &Section,
                              CopyRelocs &CopyRelocSet) override;

  bool needsSerialScan(const Relocation &Reloc,
                       const ELFSection &Section) const override;

private:
  enum class RelocationScanKind {
    None,
    Absolute,
    Prel,
    Branch,
    Adr,
    GOT,
    TLSIE,
    TLSDESC,
  };

  RelocationScanKind getRelocationScanKind(Relocation::Type Type) const;

  bool isPICRelocTypeSupported(const Relocation &Reloc) const override;
  bool relocNeedsDynRel(Relocation &Reloc) const;

  void scanLocalReloc(InputFile &SourceInput, Relocation &Reloc,
                      const ELFSection &SourceSection);

  void scanGlobalReloc(InputFile &SourceInput, Relocation &Reloc,
                       eld::IRBuilder &Builder, ELFSection &SourceSection,
                       CopyRelocs &);

  void handleScanForNonPreemptibleIFunc(Relocation &R, ELFObjectFile *Obj);

  bool isGOTBasedInstrRelocation(Relocation::Type RelocType) const;

  bool isAbsDataRelocation(Relocation::Type RelocType) const;

  bool isPRelAdrRelocation(Relocation::Type RelocType) const;

  bool isUnsupportedIFuncRelocation(Relocation::Type RelocType) const;

  bool isControlFlowRelocation(Relocation::Type RelocType) const;

private:
  AArch64LDBackend &TargetBackend;
};

} // namespace eld
#endif
