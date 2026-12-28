//===- HexagonAbsoluteStub.h-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//

#ifndef ELD_HEXAGON_ABSOLUTE_STUB_H
#define ELD_HEXAGON_ABSOLUTE_STUB_H

#include "eld/Fragment/Stub.h"
#include "llvm/Support/DataTypes.h"
#include <mutex>
#include <string>
#include <vector>

namespace eld {

class Relocation;
class ResolveInfo;

/** \class HexagonAbsoluteStub
 *  \brief Hexagon stub for abs long call from source to target
 *
 */
class HexagonAbsoluteStub : public Stub {
public:
  HexagonAbsoluteStub(bool IsOutputPIC);

  ~HexagonAbsoluteStub() override;

  // observers
  const std::string &getName() const override;

  const uint8_t *getContent() const override;

  size_t getAlignment() const override;

  HexagonAbsoluteStub(const HexagonAbsoluteStub &);

  HexagonAbsoluteStub &operator=(const HexagonAbsoluteStub &);

  /// for doClone
  HexagonAbsoluteStub(const uint8_t *Data, size_t Size,
                      const_fixup_iterator Begin, const_fixup_iterator End,
                      size_t Align);

  HexagonAbsoluteStub(const uint8_t *Data, size_t Size, uint32_t Align);

  virtual Stub *clone(InputFile *, Relocation *, eld::IRBuilder *,
                      const LinkerConfig &Config) override;

  virtual Stub *clone(InputFile *, Relocation *, Fragment *Frag,
                      eld::IRBuilder *, const LinkerConfig &Config) override;

  virtual bool isRelocInRange(const Relocation *Reloc, int64_t TargetAddr,
                              int64_t &Offset, Module &Module,
                              const LinkerConfig &Config) const override;

  virtual uint32_t getRealAddend(const Relocation &,
                                 DiagnosticEngine *) const override;

  bool isCompatible(Stub *S) const override { return true; }

private:
  std::string StubName = "__trampoline";
  static const uint32_t TEMPLATE[];
  static const uint32_t TEMPLATE_PIC[];
  const uint8_t *Instructions = nullptr;
  std::mutex Mutex;
};

} // namespace eld

#endif
