//===- THMToARMStub.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "THMToARMStub.h"
#include "ARMLDBackend.h"
#include "ARMRelocator.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// THMToARMStub
//===----------------------------------------------------------------------===//
const uint32_t THMToARMStub::PIC_TEMPLATE[] = {
    0x46c04778, // bx    pc ... nop
    0xe59fc000, // ldr   ip, [pc, #0]
    0xe08cf00f, // add   pc, ip, pc
    0x0         // dcd   R_ARM_REL32(X)
};

const uint32_t THMToARMStub::TEMPLATE[] = {
    0x46c04778, // bx    pc ... nop
    0xe51ff004, // ldr   pc, [pc, #-4]
    0x0         // dcd   R_ARM_ABS32(X)
};

const uint32_t THMToARMStub::TEMPLATE_MOV[] = {
    0x0c00f240, // movw  ip, R_ARM_THM_MOVW_ABS_NC(X)
    0x0c00f2c0, // movt  ip, R_ARM_THM_MOVT_ABS(X)
    0x46c04760  // bx    ip ... nop
};

ARMGNULDBackend *THMToARMStub::TargetBackend = nullptr;

THMToARMStub::THMToARMStub(uint32_t Type, ARMGNULDBackend *Target)
    : VeneerType(Type) {
  if (Type == ARMGNULDBackend::VENEER_PIC) {
    Instructions = PIC_TEMPLATE;
    ThisSize = sizeof(PIC_TEMPLATE);
    addFixup(12u, -4, llvm::ELF::R_ARM_REL32);
  } else if (Type == ARMGNULDBackend::VENEER_MOV) {
    Instructions = TEMPLATE_MOV;
    ThisSize = sizeof(TEMPLATE_MOV);
    addFixup(0u, 0x0, llvm::ELF::R_ARM_THM_MOVW_ABS_NC);
    addFixup(4u, 0x0, llvm::ELF::R_ARM_THM_MOVT_ABS);
  } else {
    Instructions = TEMPLATE;
    ThisSize = sizeof(TEMPLATE);
    addFixup(8u, 0x0, llvm::ELF::R_ARM_ABS32);
  }
  Alignment = getAlignment();
  TargetBackend = Target;
}

/// for doClone
THMToARMStub::THMToARMStub(const uint32_t *Data, size_t Size,
                           const_fixup_iterator Begin, const_fixup_iterator End,
                           size_t Align, uint32_t NumStub)
    : Instructions(Data), StubCount(NumStub) {
  ThisSize = Size;
  Alignment = Align;
  for (auto it = Begin, ie = End; it != ie; ++it)
    addFixup(**it);
}

THMToARMStub::~THMToARMStub() = default;

// Find out if this stub is the appropriate
// stub for the StubFactory to use when creating
// a branch island.
bool THMToARMStub::isNeeded(const Relocation *Reloc, int64_t TargetValue,
                            Module &Module, const LinkerConfig &Config) const {
  int64_t Offset = 0;
  // Microcontrollers cannot branch to ARM.
  if (Reloc && TargetBackend->isMicroController())
    return false;
  if ((TargetValue & 0x1) != 0 &&
      !(Reloc->getSymInfo()->reserved() & Relocator::ReservePLT))
    return false;
  // always need a stub to switch mode for JUMp24
  if (Reloc->getType() == llvm::ELF::R_ARM_THM_JUMP24) {
    return true;
  }
  // Other relocation needs stub only if it cannot reach
  // the target (a code rewrite is not enough)
  return !isRelocInRange(Reloc, TargetValue, Offset, Module, Config);
}

bool THMToARMStub::isRelocInRange(const class Relocation *Reloc,
                                  int64_t TargetValue, int64_t &Offset,
                                  Module &Module,
                                  const LinkerConfig &Config) const {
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

const std::string &THMToARMStub::getName() const { return StubName; }

const uint8_t *THMToARMStub::getContent() const {
  return reinterpret_cast<const uint8_t *>(Instructions);
}

size_t THMToARMStub::getAlignment() const { return 4u; }

// for T bit of this stub
uint64_t THMToARMStub::initSymValue() const { return 0x1; }

Stub *THMToARMStub::clone(InputFile *F, Relocation *R, eld::IRBuilder *Builder,
                          const LinkerConfig &Config) {
  if (R && TargetBackend->isMicroController()) {
    const GeneralOptions &options = Config.getOptions();
    Config.getDiagEngine()->raise(Diag::branch_to_arm_code_not_allowed)
        << R->getSymInfo()->getNameData()
        << Relocation::getFragmentPath(
               nullptr, R->getTargetRef()->getFragment(), options);
    return nullptr;
  }
  Stub *S = make<THMToARMStub>(Instructions, ThisSize, getFixups().begin(),
                               getFixups().end(), Alignment, StubCount++);
  uint32_t DataOffset = 0;
  Builder->addLinkerInternalLocalSymbol(F,
                                        "$t.t2a." + std::to_string(StubCount),
                                        eld::make<FragmentRef>(*S, 0), 0);
  if (VeneerType == ARMGNULDBackend::VENEER_PIC) {
    DataOffset = 12;
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$a.t2a." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 4), 0);
  } else if (VeneerType == ARMGNULDBackend::VENEER_MOV)
    DataOffset = 0;
  else {
    Builder->addLinkerInternalLocalSymbol(F,
                                          "$a.t2a." + std::to_string(StubCount),
                                          eld::make<FragmentRef>(*S, 4), 0);
    DataOffset = 8;
  }

  if (DataOffset)
    Builder->addLinkerInternalLocalSymbol(
        F, "$d.t2a." + std::to_string(StubCount),
        eld::make<FragmentRef>(*S, DataOffset), 0);
  return S;
}

std::string THMToARMStub::getStubName(const Relocation &Reloc, bool IsClone,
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
