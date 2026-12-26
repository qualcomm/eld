//===- AArch64FarcallStub.h------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_AARCH64_FARCALL_STUB_H
#define ELD_AARCH64_FARCALL_STUB_H

#include "eld/Fragment/Stub.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {

class Module;
class Relocation;
class ResolveInfo;

/** \class AArch64FarcallStub
 *  \brief AArch64 stub for far call from source to target
 *
 */
class AArch64FarcallStub : public Stub {
public:
  AArch64FarcallStub(bool IsOutputPIC);

  ~AArch64FarcallStub();

  // observers
  const std::string &getName() const override;

  const uint8_t *getContent() const override;

  size_t getAlignment() const override;

  AArch64FarcallStub(const AArch64FarcallStub &);

  AArch64FarcallStub &operator=(const AArch64FarcallStub &);

  /// for doClone
  AArch64FarcallStub(const uint32_t *Data, size_t Size,
                     const_fixup_iterator FixupBegin,
                     const_fixup_iterator FixupEnd, size_t Align);

  Stub *clone(InputFile *, Relocation *, eld::IRBuilder *,
              const LinkerConfig &Config) override;

  bool isRelocInRange(const Relocation *Reloc, int64_t TargetAddr,
                      int64_t &Offset, Module &M,
                      const LinkerConfig &Config) const override;

  bool shouldUsePLTAddrForRangeCheck() const override { return true; }

  uint32_t getRealAddend(const Relocation &Reloc,
                         DiagnosticEngine *) const override {
    return 0;
  }

private:
  std::string StubName = "__trampoline";
  static const uint32_t TEMPLATE[];
  static const uint32_t TEMPLATE_PIC[];
  const uint32_t *InstructionData = nullptr;
};

} // namespace eld

#endif
