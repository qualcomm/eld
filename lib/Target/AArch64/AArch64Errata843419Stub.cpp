//===- AArch64Errata843419Stub.cpp-----------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "AArch64Errata843419Stub.h"
#include "AArch64InsnHelpers.h"
#include "AArch64LDBackend.h"
#include "AArch64RelocationHelpers.h"
#include "AArch64Relocator.h"
#include "eld/BranchIsland/BranchIsland.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

#define FITS_IN_NBITS(D, B)                                                    \
  ((uint64_t)labs(D) < (~(~(uint64_t)0 << ((B) - 1)) & -(4 * 4)))

//===----------------------------------------------------------------------===//
// AArch64Errata843419Stub
//===----------------------------------------------------------------------===//
const uint32_t AArch64Errata843419Stub::TEMPLATE[] = {
    0x00000000, // Placeholder for erratum insn
    0x00000000, // Placeholder for branch instruction
};

AArch64Errata843419Stub::AArch64Errata843419Stub()
    : StubName("erratum_prototype"), InstructionData(TEMPLATE),
      StubSize(sizeof(TEMPLATE)) {
  addFixup(0x0, 0, R_AARCH64_COPY_INSN);
  addFixup(0x4, 0, llvm::ELF::R_AARCH64_JUMP26);
}

/// for doClone
AArch64Errata843419Stub::AArch64Errata843419Stub(
    const uint32_t *Data, size_t Size, const_fixup_iterator FixupBegin,
    const_fixup_iterator FixupEnd, size_t Align)
    : StubName("__errata"), InstructionData(Data), StubSize(Size) {
  Alignment = Align;
  for (auto It = FixupBegin, Ie = FixupEnd; It != Ie; ++It)
    addFixup(**It);
}

bool AArch64Errata843419Stub::isRelocInRange(const Relocation *Reloc,
                                             int64_t FragAddr, int64_t &Offset,
                                             Module &Module,
                                             const LinkerConfig &Config) const {
  int nbits = 26;
  Offset = FragAddr;
  if (FITS_IN_NBITS(FragAddr, nbits))
    return true;
  return false;
}

const uint8_t *AArch64Errata843419Stub::getContent() const {
  return reinterpret_cast<const uint8_t *>(InstructionData);
}

size_t AArch64Errata843419Stub::getSize() const { return StubSize; }

size_t AArch64Errata843419Stub::getAlignment() const { return 8u; }

const std::string &AArch64Errata843419Stub::getName() const { return StubName; }

Stub *AArch64Errata843419Stub::clone(InputFile *, Relocation *R,
                                     eld::IRBuilder *,
                                     const LinkerConfig &Config) {
  return make<AArch64Errata843419Stub>(InstructionData, StubSize,
                                       getFixups().begin(), getFixups().end(),
                                       Alignment);
}

} // namespace eld
