//===- RISCVRelocator.h----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef RISCV_RELOCATION_FACTORY_H
#define RISCV_RELOCATION_FACTORY_H

#include "RISCVLDBackend.h"
#include "RISCVRelocationInternal.h"
#include "eld/Target/Relocator.h"
#include <mutex>

namespace eld {

class ResolveInfo;
class LinkerConfig;

/** \class RISCVRelocator
 *  \brief RISCVRelocator creates and destroys the RISCV relocations.
 *
 */
class RISCVRelocator : public Relocator {
public:
  RISCVRelocator(RISCVLDBackend &Parent, LinkerConfig &Config,
                 Module &LinkModule);

  Result applyRelocation(Relocation &RelocationToProcess) override;

  // Handle partial linking
  void partialScanRelocation(Relocation &RelocToProcess,
                             const ELFSection &RelocSection) override;

  RISCVLDBackend &getTarget() override;

  const RISCVLDBackend &getTarget() const override;

  const char *getName(Relocation::Type RelocType) const override;

  uint32_t getNumRelocs() const override;

  Size getSize(Relocation::Type RelocType) const override;

  bool is32bit() const { return getConfig().getTargetOptions().is32Bits(); }

protected:
  bool isRelocSupported(const Relocation &Reloc) const override;

  void scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                              ELFSection &Section,
                              CopyRelocs &CopyRelocSet) override;

  bool needsSerialScan(const Relocation &Reloc,
                       const ELFSection &Section) const override;

private:
  enum class RelocationScanKind {
    None,
    Address,
    GOT,
    TLSGD,
    TLSGOT,
    Calls,
    TLSDESC,
  };

  RelocationScanKind getRelocationScanKind(Relocation::Type Type) const;

  bool isPICRelocTypeSupported(const Relocation &reloc) const override;

  virtual void scanLocalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                              eld::IRBuilder &Builder,
                              ELFSection &RelocSection);

  virtual void scanGlobalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                               eld::IRBuilder &Builder,
                               ELFSection &RelocSection, CopyRelocs &);

  RISCVGOT *getTLSModuleID(ResolveInfo *R, bool isStatic);

  RISCVGOT *getTLSModuleID(ResolveInfo *rsym);

  void handleScanForNonPreemptibleIFunc(Relocation &R, ELFObjectFile *Obj);

  /// Returns true if the relocation is a non-TLS instruction relocation whose
  /// computation uses GOT entry of the symbol.
  bool isRegularGOTInstrRelocation(Relocation::Type relocType) const;

  /// Returns true if the relocation is an absolute or PCREl relocation designed
  /// for data section of the program.
  bool isAbsDataRelocation(Relocation::Type relocType) const;

  /// Returns true if the relocation is used for computing an absolute
  /// or a PC-relative address.
  ///
  /// This function returns false for PCREL_LO12_I and PCREL_LO12_S because
  /// these relocations may be used to construct a GOT address depending upon
  /// the corresponding Hi-relocation.
  bool isAbsOrPCRELAddressInstrRelocation(Relocation::Type relocType) const;

  /// Returns true if the relocation is a non-TLS non-call instruction
  /// relocation used for computing address.
  bool isRegularAddressInstrRelocation(Relocation::Type relocType) const;

  bool isControlFlowRelocation(Relocation::Type relocType) const;

public:
  RISCVLDBackend &TargetBackend;

private:
  std::mutex TargetRelocationMutex;
};

} // namespace eld

#endif
