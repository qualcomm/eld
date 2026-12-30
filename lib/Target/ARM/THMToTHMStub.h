//===- THMToTHMStub.h------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef TARGET_ARM_THMTOTHMSTUB_H
#define TARGET_ARM_THMTOTHMSTUB_H

#include "eld/Fragment/Stub.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {

class DiagnosticEngine;
class ARMGNULDBackend;
class Relocation;
class ResolveInfo;
class Module;

/** \class THMToTHMStub
 *  \brief ARM stub for long call from ARM source to ARM target
 *
 */
class THMToTHMStub : public Stub {
public:
  THMToTHMStub(uint32_t Type, ARMGNULDBackend *Target);

  ~THMToTHMStub() override;

  // observers
  const std::string &getName() const override;

  const uint8_t *getContent() const override;

  size_t getAlignment() const override;

  // for T bit of this stub
  uint64_t initSymValue() const override;

  THMToTHMStub(const THMToTHMStub &);

  THMToTHMStub &operator=(const THMToTHMStub &);

  /// for doClone
  THMToTHMStub(const uint32_t *Data, size_t Size, const_fixup_iterator Begin,
               const_fixup_iterator End, size_t Align, uint32_t NumSub);

  /// doClone
  Stub *clone(InputFile *, Relocation *, eld::IRBuilder *,
              const LinkerConfig &Config) override;

  bool isNeeded(const Relocation *Reloc, int64_t TargetValue, Module &Module,
                const LinkerConfig &Config) const override;

  bool isRelocInRange(const Relocation *Reloc, int64_t TargetAddr,
                      int64_t &Offset, Module &Module,
                      const LinkerConfig &Config) const override;

  bool supportsPIC() const override { return true; }

  std::string getStubName(const Relocation &Reloc, bool IsClone,
                          bool IsSectionRelative, int64_t NumBranchIsland,
                          int64_t NumClone, uint32_t RelocAddend,
                          bool UseOldStyleTrampolineName) const override;

  bool isCompatible(Stub *S) const override {
    return S->getName() == getName();
  }

private:
  std::string StubName = "T2T_veneer";
  static const uint32_t PIC_TEMPLATE[];
  static const uint32_t TEMPLATE[];
  static const uint32_t TEMPLATE_MOV[];
  static const uint32_t TEMPLATE_THUMB1[];
  const uint32_t *Instructions = nullptr;
  static ARMGNULDBackend *TargetBackend;
  uint32_t StubCount = 0;
  uint32_t VeneerType;
};

} // namespace eld

#endif
