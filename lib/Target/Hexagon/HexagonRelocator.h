//===- HexagonRelocator.h--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef HEXAGON_RELOCATION_FACTORY_H
#define HEXAGON_RELOCATION_FACTORY_H

#include "HexagonLDBackend.h"
#include "eld/Target/Relocator.h"
#include <mutex>

#define POSITION_OF_PACKET_BITS 14
#define MASK_END_PACKET (3 << POSITION_OF_PACKET_BITS)
#define END_OF_PACKET (3 << POSITION_OF_PACKET_BITS)
#define END_OF_DUPLEX (0 << POSITION_OF_PACKET_BITS)

namespace eld {

class ResolveInfo;
class LinkerConfig;

/** \class HexagonRelocator
 *  \brief HexagonRelocator creates and destroys the Hexagon relocations.
 *
 */
class HexagonRelocator : public Relocator {
public:
  HexagonRelocator(HexagonLDBackend &Parent, LinkerConfig &Config,
                   Module &LinkModule);

  Result applyRelocation(Relocation &RelocationToProcess) override;

  uint32_t getAddend(const Relocation *R) const override {
    return R->getAddend() - getTarget().getPacketOffset(*R);
  }

  /// Merge string relocations are modified to point directly to the string so
  /// the addend needs to be adjusted. For PCREL relocations this sets the
  /// addend to the packet offset. For all other relocations the addend is zero.
  void adjustAddend(Relocation *R) const override {
    R->setAddend(getTarget().getPacketOffset(*R));
  }

  // Handle partial linking
  void partialScanRelocation(Relocation &RelocToProcess,
                             const ELFSection &RelocSection) override;

  HexagonLDBackend &getTarget() override { return TargetBackend; }

  const HexagonLDBackend &getTarget() const override { return TargetBackend; }

  const char *getName(Relocation::Type RelocType) const override;

  Size getSize(Relocation::Type RelocType) const override;

  HexagonGOT *getTLSModuleID(ResolveInfo *Rsym);

  uint32_t getNumRelocs() const override;

protected:
  void defineSymbolforGuard(eld::IRBuilder &Linker, ResolveInfo *Symbol,
                            HexagonLDBackend &Target);

  bool isRelocSupported(const Relocation &Reloc) const override;

  void scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                              ELFSection &Section,
                              CopyRelocs &CopyRelocSet) override;

  bool needsSerialScan(const Relocation &Reloc,
                       const ELFSection &Section) const override;

private:
  enum class RelocationScanKind {
    None,
    Absolute,
    GOTRelative,
    GOT,
    TLSGD,
    TLSLD,
    TLSGDPLT,
    TLSLDPLT,
    Branch,
    PCRelative,
    IE,
  };

  RelocationScanKind getRelocationScanKind(Relocation::Type Type) const;

  bool isPICRelocTypeSupported(const Relocation &Reloc) const override;
  virtual void scanLocalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                              eld::IRBuilder &Builder,
                              ELFSection &RelocSection);

  virtual void scanGlobalReloc(InputFile &LinkInput, Relocation &RelocToProcess,
                               eld::IRBuilder &Builder,
                               ELFSection &RelocSection, CopyRelocs &);

  void CreateGOTAbsolute(ELFObjectFile *Obj, const Relocation &RelocToProcess);
  void CreateGOTGD(ELFObjectFile *Obj, const Relocation &RelocToProcess,
                   bool Global);
  void CreateGOTIE(ELFObjectFile *Obj, const Relocation &RelocToProcess);
  void CreatePLT(ELFObjectFile *Obj, ResolveInfo *Info);
  void CreateTLSPLT(ELFObjectFile *Obj, Relocation &RelocToProcess,
                    HexagonTLSStub::StubType StaticStub,
                    HexagonTLSStub::StubType DynStub);

  HexagonLDBackend &TargetBackend;
  LDSymbol *GuardSymbol = nullptr;
};

} // namespace eld

#endif
