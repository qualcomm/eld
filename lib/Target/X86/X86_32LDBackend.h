//===- X86_32LDBackend.h-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
// Refer to eld/Target/GNULDBackend.h for additional hooks.
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_X86_32_LD_BACKEND_H
#define ELD_TARGET_X86_32_LD_BACKEND_H

#include "eld/Target/GNULDBackend.h"

namespace eld {

class X86_32Info;
class X86_32GOTPLT0;

class X86_32LDBackend : public GNULDBackend {
public:
  X86_32LDBackend(LinkerConfig &Config, Module &LinkModule, X86_32Info *Info);
  ~X86_32LDBackend() override;

  bool finalizeTargetSymbols() override;
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantII; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}
  bool initRelocator() override;
  Relocation::Type getCopyRelType() const override;
  void initTargetSections(ObjectBuilder &Builder) override;
  void initDynamicSections(InputFile &Input) override;
  void initTargetSymbols() override;
  void initializeAttributes() override;

  // Ensure that the i386 GOTPLT0 header exists when GOT-base relocations are
  // used, even if no imported symbols need GOT slots.
  void ensureGOTPLT0();
  void ensureGOTBaseRelocations();

  std::size_t PLTEntriesCount() const override { return 0; }
  std::size_t GOTEntriesCount() const override { return 0; }

  Stub *getBranchIslandStub(Relocation *Reloc,
                            int64_t TargetValue) const override {
    return nullptr;
  }

private:
  bool defineGOTSymbol();

  X86_32GOTPLT0 *getGOTPLT0Entry() const { return GOTPLT0Entry; }
  void setGOTPLT0Entry(X86_32GOTPLT0 *Entry) { GOTPLT0Entry = Entry; }

  bool hasGOTBaseRelocations() const { return HasGOTBaseRelocations; }

  size_t getRelEntrySize() override { return 8; }
  size_t getRelaEntrySize() override { return 0; }

  Relocator *TargetRelocator = nullptr;
  X86_32GOTPLT0 *GOTPLT0Entry = nullptr;
  bool HasGOTBaseRelocations = false;
};

GNULDBackend *createX86_32LDBackend(LinkerConfig &, Module &LinkModule);

} // namespace eld

#endif
