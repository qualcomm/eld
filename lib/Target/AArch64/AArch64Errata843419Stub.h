//===- AArch64Errata843419Stub.h-------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef TARGET_AARCH64_AARCH64ERRATA843419STUB
#define TARGET_AARCH64_AARCH64ERRATA843419STUB

#include "eld/Fragment/Stub.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {

class Module;
class BranchIsland;
class FragmentRef;
class IRBuilder;

class AArch64Errata843419Stub : public Stub {
public:
  AArch64Errata843419Stub();

  AArch64Errata843419Stub(const uint32_t *Data, size_t Size,
                          const_fixup_iterator FixupBegin,
                          const_fixup_iterator FixupEnd, size_t Align);

  virtual ~AArch64Errata843419Stub() {}

  virtual Stub *clone(InputFile *, Relocation *, eld::IRBuilder *,
                      const LinkerConfig &Config) override;

  virtual bool isRelocInRange(const Relocation *Reloc, int64_t FragAddr,
                              int64_t &Offset, Module &Module,
                              const LinkerConfig &Config) const override;

  virtual const std::string &getName() const override;

  virtual const uint32_t *getData() const { return InstructionData; }

  virtual const uint8_t *getContent() const override;

  virtual size_t getSize() const override;

  virtual size_t getAlignment() const override;

private:
  static const uint32_t TEMPLATE[];

private:
  std::string StubName;
  const uint32_t *InstructionData;
  size_t StubSize;
};

} // namespace eld

#endif
