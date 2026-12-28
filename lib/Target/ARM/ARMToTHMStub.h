//===- ARMToTHMStub.h------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef TARGET_ARM_ARMTOTHMSTUB_H
#define TARGET_ARM_ARMTOTHMSTUB_H

#include "eld/Fragment/Stub.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {
class ARMGNULDBackend;
class Relocation;
class ResolveInfo;
class Module;

/** \class ARMToTHMStub
 *  \brief ARM stub for long call from ARM source to ARM target
 *
 */
class ARMToTHMStub : public Stub {
public:
  ARMToTHMStub(uint32_t Type, ARMGNULDBackend *Target);

  ~ARMToTHMStub() override;

  // observers
  const std::string &getName() const override;

  const uint8_t *getContent() const override;

  size_t getAlignment() const override;

  ARMToTHMStub(const ARMToTHMStub &);

  ARMToTHMStub &operator=(const ARMToTHMStub &);

  /// for doClone
  ARMToTHMStub(const uint32_t *Data, size_t Size, const_fixup_iterator Begin,
               const_fixup_iterator End, size_t Align, uint32_t NumStub);

  /// doClone
  Stub *clone(InputFile *, Relocation *, eld::IRBuilder *,
              const LinkerConfig &Config) override;

  bool isNeeded(const Relocation *Reloc, int64_t TargetValue, Module &Module,
                const LinkerConfig &Config) const override;

  bool supportsPIC() const override { return true; }

  bool isRelocInRange(const Relocation *Reloc, int64_t TargetAddr,
                      int64_t &Offset, Module &Module,
                      const LinkerConfig &Config) const override;

  std::string getStubName(const Relocation &Reloc, bool IsClone,
                          bool IsSectionRelative, int64_t NumBranchIsland,
                          int64_t NumClone, uint32_t RelocAddend,
                          bool UseOldStyleTrampolineName) const override;

  bool isCompatible(Stub *S) const override {
    return S->getName() == getName();
  }

private:
  std::string StubName = "A2T_veneer";
  static const uint32_t PIC_TEMPLATE[];
  static const uint32_t TEMPLATE[];
  static const uint32_t TEMPLATE_MOV[];
  const uint32_t *Instructions = nullptr;
  static ARMGNULDBackend *TargetBackend;
  uint32_t StubCount = 0;
  uint32_t VeneerType;
};

} // namespace eld

#endif
