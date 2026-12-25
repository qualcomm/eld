//===- x86_64Relocator.h---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef X86_64_RELOCATION_FACTORY_H
#define X86_64_RELOCATION_FACTORY_H

#include "eld/Target/Relocator.h"
#include "x86_64LDBackend.h"
#include <mutex>

#define POSITION_OF_PACKET_BITS 14
#define MASK_END_PACKET (3 << POSITION_OF_PACKET_BITS)
#define END_OF_PACKET (3 << POSITION_OF_PACKET_BITS)
#define END_OF_DUPLEX (0 << POSITION_OF_PACKET_BITS)

namespace eld {

class ResolveInfo;
class LinkerConfig;

/** \class x86_64Relocator
 *  \brief x86_64Relocator creates and destroys the x86_64 relocations.
 *
 */
class x86_64Relocator : public Relocator {
public:
  x86_64Relocator(x86_64LDBackend &Parent, LinkerConfig &Config,
                  Module &LinkModule);

  Result applyRelocation(Relocation &RelocationToProcess) override;

  // Handle partial linking
  void partialScanRelocation(Relocation &RelocToProcess,
                             const ELFSection &RelocSection) override;

  x86_64LDBackend &getTarget() override { return TargetBackend; }

  const x86_64LDBackend &getTarget() const override { return TargetBackend; }

  const char *getName(Relocation::Type RelocType) const override;

  Size getSize(Relocation::Type RelocType) const override;

  uint32_t getNumRelocs() const override;

  void computeTLSOffsets() override;

protected:
  void defineSymbolforGuard(eld::IRBuilder &Linker, ResolveInfo *Symbol,
                            x86_64LDBackend &Target);

  bool isRelocSupported(const Relocation &Reloc) const override;

  bool isPICRelocTypeSupported(const Relocation &Reloc) const override;

  bool reportNonPICRelocation(const Relocation &Reloc) const override;

  void scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                              ELFSection &Section,
                              CopyRelocs &CopyRelocSet) override;

  bool needsSerialScan(const Relocation &Reloc,
                       const ELFSection &Section) const override;

private:
  enum class RelocationScanKind {
    None,
    Absolute64,
    AbsoluteNarrow,
    PLT,
    GOT,
    GOTPCRELX,
    GOTTPOFF,
    TLSGD,
    TLSLD,
  };

  RelocationScanKind getRelocationScanKind(Relocation::Type Type) const;

  virtual void scanLocalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                              eld::IRBuilder &Builder,
                              ELFSection &RelocSection);

  virtual void scanGlobalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                               eld::IRBuilder &Builder,
                               ELFSection &RelocSection, CopyRelocs &);

  x86_64GOT *getTLSModuleID(ResolveInfo *R, bool isStatic = false);

  x86_64LDBackend &TargetBackend;
};

} // namespace eld

#endif
