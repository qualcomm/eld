//===- ARMToTHMStub.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "ARMToTHMStub.h"
#include "ARMLDBackend.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ARMToTHMStub
//===----------------------------------------------------------------------===//
const uint32_t ARMToTHMStub::PIC_TEMPLATE[] = {
    0xe59fc004, // ldr   r12, [pc, #4]
    0xe08fc00c, // add   ip, pc, ip
    0xe12fff1c, // bx    ip
    0x0         // dcd   R_ARM_REL32(X)
};

const uint32_t ARMToTHMStub::TEMPLATE[] = {
    0xe59fc000, // ldr   ip, [pc, #0]
    0xe12fff1c, // bx    ip
    0x0         // dcd   R_ARM_ABS32(X)
};

const uint32_t ARMToTHMStub::TEMPLATE_MOV[] = {
    0xe300c000, // movw  ip, R_ARM_MOVW_ABS_NC(X)
    0xe340c000, // movt  ip, R_ARM_MOVT_ABS(X)
    0xe12fff1c, // bx    ip
};

ARMGNULDBackend *ARMToTHMStub::TargetBackend = nullptr;

ARMToTHMStub::ARMToTHMStub(uint32_t Type, ARMGNULDBackend *Target)
    : VeneerType(Type) {
  if (Type == ARMGNULDBackend::VENEER_PIC) {
    Instructions = PIC_TEMPLATE;
    ThisSize = sizeof(PIC_TEMPLATE);
    addFixup(12u, 0x0, llvm::ELF::R_ARM_REL32);
  } else if (Type == ARMGNULDBackend::VENEER_MOV) {
    Instructions = TEMPLATE_MOV;
    ThisSize = sizeof(TEMPLATE_MOV);
    addFixup(0u, 0x0, llvm::ELF::R_ARM_MOVW_ABS_NC);
    addFixup(4u, 0x0, llvm::ELF::R_ARM_MOVT_ABS);
  } else {
    Instructions = TEMPLATE;
    ThisSize = sizeof(TEMPLATE);
    addFixup(8u, 0x0, llvm::ELF::R_ARM_ABS32);
  }
  Alignment = getAlignment();
  TargetBackend = Target;
}

/// for doClone
ARMToTHMStub::ARMToTHMStub(const uint32_t *Data, size_t Size,
                           const_fixup_iterator Begin, const_fixup_iterator End,
                           size_t Align, uint32_t NumStub)
    : Instructions(Data), StubCount(NumStub) {
  ThisSize = Size;
  Alignment = Align;
  for (auto it = Begin, ie = End; it != ie; ++it)
    addFixup(**it);
}

ARMToTHMStub::~ARMToTHMStub() = default;

// Find out if this stub is the appropriate
// stub for the StubFactory to use when creating
// a branch island.
bool ARMToTHMStub::isNeeded(const Relocation *Reloc, int64_t TargetValue,
                            Module &Module, const LinkerConfig &Config) const {
  int64_t Offset = 0;
  // Cannot have ARM to THM stub for an ARM target
  if ((TargetValue & 0x1) == 0)
    return false;
  // Below relocations are for opcode that cannot be rewritten,
  // so this stub can be used in these cases. The stub will be cloned
  // only if it is unreachable
  switch (Reloc->getType()) {
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_JUMP24:
  case llvm::ELF::R_ARM_PLT32:
    return true;
  }
  return !isRelocInRange(Reloc, TargetValue, Offset, Module, Config);
}

// Check is the stub can be reused or a new one is needed.
bool ARMToTHMStub::isRelocInRange(const Relocation *Reloc, int64_t TargetValue,
                                  int64_t &Offset, Module &Module,
                                  const LinkerConfig &Config) const {
  switch (Reloc->getType()) {
  case llvm::ELF::R_ARM_CALL:
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_JUMP24:
  case llvm::ELF::R_ARM_PLT32: {
    // FIXME: Assuming blx is available (i.e., target is armv5 or above!)
    // then, we do not need a stub unless the branch target is too far.
    // TODO: Find real addend from opcode and add to bias below
    int addend = Reloc->getAddend() + 8;
    Offset = TargetValue + addend - Reloc->place(Module, Config);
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

const std::string &ARMToTHMStub::getName() const { return StubName; }

const uint8_t *ARMToTHMStub::getContent() const {
  return reinterpret_cast<const uint8_t *>(Instructions);
}

size_t ARMToTHMStub::getAlignment() const { return 4u; }

Stub *ARMToTHMStub::clone(InputFile *F, Relocation *, eld::IRBuilder *Builder,
                          const LinkerConfig &Config) {
  Stub *S = make<ARMToTHMStub>(Instructions, ThisSize, getFixups().begin(),
                               getFixups().end(), Alignment, StubCount++);
  Builder->addLinkerInternalLocalSymbol(F,
                                        "$a.a2t." + std::to_string(StubCount),
                                        eld::make<FragmentRef>(*S, 0), 0);
  uint32_t DataOffset = 0;
  if (VeneerType == ARMGNULDBackend::VENEER_PIC)
    DataOffset = 12;
  else if (VeneerType == ARMGNULDBackend::VENEER_MOV)
    DataOffset = 0;
  else
    DataOffset = 8;

  if (DataOffset)
    Builder->addLinkerInternalLocalSymbol(
        F, "$d.a2t." + std::to_string(StubCount),
        eld::make<FragmentRef>(*S, DataOffset), 0);
  return S;
}

std::string ARMToTHMStub::getStubName(const Relocation &Reloc, bool IsClone,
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
