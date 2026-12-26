//===- ARMToARMStub.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "ARMToARMStub.h"
#include "ARMLDBackend.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ARMToARMStub
//===----------------------------------------------------------------------===//
const uint32_t ARMToARMStub::PIC_TEMPLATE[] = {
    0xe59fc000, // ldr   r12, [pc]
    0xe08ff00c, // add   pc, pc, ip
    0x0         // dcd   R_ARM_REL32(X-4)
};

const uint32_t ARMToARMStub::TEMPLATE[] = {
    0xe51ff004, // ldr   pc, [pc, #-4]
    0x0         // dcd   R_ARM_ABS32(X)
};

ARMGNULDBackend *ARMToARMStub::TargetBackend = nullptr;

ARMToARMStub::ARMToARMStub(uint32_t Type, ARMGNULDBackend *Target)
    : VeneerType(Type) {
  if (Type == ARMGNULDBackend::VENEER_PIC) {
    Instructions = PIC_TEMPLATE;
    ThisSize = sizeof(PIC_TEMPLATE);
    addFixup(8u, -4, llvm::ELF::R_ARM_REL32);
  } else {
    Instructions = TEMPLATE;
    ThisSize = sizeof(TEMPLATE);
    addFixup(4u, 0x0, llvm::ELF::R_ARM_ABS32);
  }
  Alignment = getAlignment();
  TargetBackend = Target;
}

ARMToARMStub::ARMToARMStub(const uint32_t *Data, size_t Size,
                           const_fixup_iterator Begin, const_fixup_iterator End,
                           size_t Align, uint32_t NumStub)
    : Instructions(Data), StubCount(NumStub) {
  ThisSize = Size;
  Alignment = Align;
  for (auto it = Begin, ie = End; it != ie; ++it)
    addFixup(**it);
}

ARMToARMStub::~ARMToARMStub() = default;

// Find out if this stub is the appropriate
// stub for the StubFactory to use when creating
// a branch island.
bool ARMToARMStub::isNeeded(const Relocation *Reloc, int64_t TargetValue,
                            Module &Module, const LinkerConfig &Config) const {
  int64_t Offset = 0;
  // If target is thumb, ARM to ARM stub is of no use
  if ((TargetValue & 0x1) != 0)
    return false;
  // This stub is useful only if the target is ARM and
  // unreachable by the reloc.
  return !isRelocInRange(Reloc, TargetValue, Offset, Module, Config);
}

bool ARMToARMStub::isRelocInRange(const Relocation *Reloc, int64_t TargetValue,
                                  int64_t &Offset, Module &Module,
                                  const LinkerConfig &Config) const {
  switch (Reloc->getType()) {
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_CALL:
  case llvm::ELF::R_ARM_JUMP24:
  case llvm::ELF::R_ARM_PLT32: {
    // Check if the branch target is too far
    // TODO: find addend stored in opcode
    // 8 is the bias addend for branch target
    int addend = Reloc->getAddend() + 8;
    int64_t Offset = llvm::SignExtend64<32>(TargetValue + addend -
                                            Reloc->place(Module, Config));
    if ((Offset > ARMGNULDBackend::ARM_MAX_FWD_BRANCH_OFFSET) ||
        (Offset < ARMGNULDBackend::ARM_MAX_BWD_BRANCH_OFFSET)) {
      return false;
    }
    break;
  }
  default:
    break;
  }
  return true;
}

const std::string &ARMToARMStub::getName() const { return StubName; }

const uint8_t *ARMToARMStub::getContent() const {
  return reinterpret_cast<const uint8_t *>(Instructions);
}

size_t ARMToARMStub::getAlignment() const { return 4u; }

Stub *ARMToARMStub::clone(InputFile *F, Relocation *, eld::IRBuilder *Builder,
                          const LinkerConfig &Config) {
  Stub *S = make<ARMToARMStub>(Instructions, ThisSize, getFixups().begin(),
                               getFixups().end(), Alignment, StubCount++);
  Builder->addLinkerInternalLocalSymbol(F,
                                        "$a.a2a." + std::to_string(StubCount),
                                        eld::make<FragmentRef>(*S, 0), 0);
  uint32_t DataOffset = 4;

  if (VeneerType == ARMGNULDBackend::VENEER_PIC)
    DataOffset = 8;
  if (DataOffset)
    Builder->addLinkerInternalLocalSymbol(
        F, "$d.a2a." + std::to_string(StubCount),
        eld::make<FragmentRef>(*S, DataOffset), 0);
  return S;
}

std::string ARMToARMStub::getStubName(const Relocation &Reloc, bool IsClone,
                                      bool IsSectionRelative,
                                      int64_t NumBranchIsland, int64_t NumClone,
                                      uint32_t RelocAddend,
                                      bool UseOldStyleTrampolineName) const {
  (void)IsClone;
  (void)IsSectionRelative;
  (void)NumBranchIsland;
  (void)NumClone;
  (void)RelocAddend;
  std::string name("__");
  const ResolveInfo *Info = Reloc.getSymInfo();
  name += Info->getNameData() + std::string("_") + StubName +
          std::string("@island-") + std::to_string(StubCount);
  return name;
}
