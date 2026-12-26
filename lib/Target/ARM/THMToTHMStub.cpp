//===- THMToTHMStub.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "THMToTHMStub.h"
#include "ARMLDBackend.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// THMToTHMStub
//===----------------------------------------------------------------------===//
const uint32_t THMToTHMStub::PIC_TEMPLATE[] = {
    0x46c04778, // bx    pc ... nop
    0xe59fc004, // ldr   r12, [pc, #4]
    0xe08fc00c, // add   ip, pc, ip
    0xe12fff1c, // bx    ip
    0x0         // dcd   R_ARM_REL32(X)
};

const uint32_t THMToTHMStub::TEMPLATE[] = {
    0x46c04778, // bx    pc ... nop
    0xe59fc000, // ldr   ip, [pc, #0]
    0xe12fff1c, // bx    ip
    0x0         // dcd   R_ARM_ABS32(X)
};

const uint32_t THMToTHMStub::TEMPLATE_MOV[] = {
    0x0c00f240, // movw  ip, R_ARM_THM_MOVW_ABS_NC(X)
    0x0c00f2c0, // movt  ip, R_ARM_THM_MOVT_ABS(X)
    0xdefe4760, // bx    ip ... trap
};

const uint32_t THMToTHMStub::TEMPLATE_THUMB1[] = {
    0x4801b403, // push {r0,r1}  ... ldr r0, [pc, #4]
    0xbd019001, // str r0, [sp, #4] ... pop {r0, pc}
    0x0         // dcd R_ARM_ABS32(X)
};

ARMGNULDBackend *THMToTHMStub::TargetBackend = nullptr;

THMToTHMStub::THMToTHMStub(uint32_t Type, ARMGNULDBackend *Target)
    : VeneerType(Type) {
  if (Type == ARMGNULDBackend::VENEER_PIC) {
    Instructions = PIC_TEMPLATE;
    ThisSize = sizeof(PIC_TEMPLATE);
    addFixup(16u, 0x0, llvm::ELF::R_ARM_REL32);
  } else if (Type == ARMGNULDBackend::VENEER_MOV) {
    Instructions = TEMPLATE_MOV;
    ThisSize = sizeof(TEMPLATE_MOV);
    addFixup(0u, 0x0, llvm::ELF::R_ARM_THM_MOVW_ABS_NC);
    addFixup(4u, 0x0, llvm::ELF::R_ARM_THM_MOVT_ABS);
  } else if (Type == ARMGNULDBackend::VENEER_THUMB1) {
    Instructions = TEMPLATE_THUMB1;
    ThisSize = sizeof(TEMPLATE_THUMB1);
    addFixup(8u, 0x0, llvm::ELF::R_ARM_ABS32);
  } else {
    Instructions = TEMPLATE;
    ThisSize = sizeof(TEMPLATE);
    addFixup(12u, 0x0, llvm::ELF::R_ARM_ABS32);
  }
  Alignment = getAlignment();
  TargetBackend = Target;
}

/// for doClone
THMToTHMStub::THMToTHMStub(const uint32_t *Data, size_t Size,
                           const_fixup_iterator Begin, const_fixup_iterator End,
                           size_t Align, uint32_t NumStub)
    : Instructions(Data), StubCount(NumStub) {
  ThisSize = Size;
  Alignment = Align;
  for (auto it = Begin, ie = End; it != ie; ++it)
    addFixup(**it);
}

THMToTHMStub::~THMToTHMStub() = default;

// Find out if this stub is the appropriate
// stub for the StubFactory to use when creating
// a branch island.
bool THMToTHMStub::isNeeded(const Relocation *Reloc, int64_t TargetValue,
                            Module &Module, const LinkerConfig &Config) const {
  int64_t Offset = 0;
  // This stub cannot be used for ARM target.
  if ((TargetValue & 0x1) == 0)
    return false;
  // The stub is needed only if the target is unreachable
  return !isRelocInRange(Reloc, TargetValue, Offset, Module, Config);
}

bool THMToTHMStub::isRelocInRange(const Relocation *Reloc, int64_t TargetValue,
                                  int64_t &Offset, Module &Module,
                                  const LinkerConfig &Config) const {
  // TODO: find addend stored in opcode
  //  is the bias addend for branch target
  int addend = Reloc->getAddend() + 4;
  Offset = TargetValue + addend - Reloc->place(Module, Config);
  switch (Reloc->getType()) {
  case llvm::ELF::R_ARM_THM_JUMP24:
  case llvm::ELF::R_ARM_THM_CALL: {
    if (TargetBackend->isJ1J2BranchEncoding())
      return llvm::isInt<THM2_MAX_BRANCH_BITS>(Offset);
    return llvm::isInt<THM_MAX_BRANCH_BITS>(Offset);
  }
  default:
    break;
  }
  return true;
}

const std::string &THMToTHMStub::getName() const { return StubName; }

const uint8_t *THMToTHMStub::getContent() const {
  return reinterpret_cast<const uint8_t *>(Instructions);
}

size_t THMToTHMStub::getAlignment() const { return 4u; }

uint64_t THMToTHMStub::initSymValue() const { return 0x1; }

Stub *THMToTHMStub::clone(InputFile *F, Relocation *, eld::IRBuilder *Builder,
                          const LinkerConfig &Config) {
  Stub *S = make<THMToTHMStub>(Instructions, ThisSize, getFixups().begin(),
                               getFixups().end(), Alignment, StubCount++);
  uint32_t DataOffset = 0;
  if (VeneerType == ARMGNULDBackend::VENEER_PIC) {
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$t.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 0), 0);
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$a.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 4), 0);
    DataOffset = 16;
  } else if (VeneerType == ARMGNULDBackend::VENEER_MOV) {
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$t.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 0), 0);
    DataOffset = 0;
  } else if (VeneerType == ARMGNULDBackend::VENEER_THUMB1) {
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$t.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 0), 0);
    DataOffset = 8;
  } else {
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$t.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 0), 0);
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$a.t2t." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 4), 0);
    DataOffset = 12;
  }

  if (DataOffset)
    Builder->addLinkerInternalLocalSymbol(
        F, "$d.t2t." + std::to_string(StubCount),
        eld::make<FragmentRef>(*S, DataOffset), 0);
  return S;
}

std::string THMToTHMStub::getStubName(const Relocation &Reloc, bool IsClone,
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
