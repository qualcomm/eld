//===- HexagonAbsoluteStub.cpp---------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "HexagonAbsoluteStub.h"
#include "HexagonLDBackend.h"
#include "HexagonRelocator.h"
#include "eld/Fragment/FragUtils.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Target/Hexagon/HexagonRelocation.h"

using namespace eld;

class IRBuilder;

//===----------------------------------------------------------------------===//
// HexagonAbsoluteStub
//===----------------------------------------------------------------------===//

const uint32_t HexagonAbsoluteStub::TEMPLATE[] = {
    0x00004000, /*  { immext(#) */
    0x5800c000, /*    jump ## } */
};

const uint32_t HexagonAbsoluteStub::TEMPLATE_PIC[] = {
    0x00004000, // {  immext(#0)
    0x6a49c00e, //   r14 = add(pc,##0) }
    0x528ec000, // {  jumpr r14 }
};

HexagonAbsoluteStub::HexagonAbsoluteStub(bool IsOutputPIC) {
  if (IsOutputPIC) {
    Instructions = (const uint8_t *)TEMPLATE_PIC;
    ThisSize = sizeof(TEMPLATE_PIC);
  } else {
    Instructions = (const uint8_t *)TEMPLATE;
    ThisSize = sizeof(TEMPLATE);
  }
  Alignment = getAlignment();
  addFixup(0u, 0x0, llvm::ELF::R_HEX_B32_PCREL_X);
  if (IsOutputPIC)
    addFixup(4u, 0x4, llvm::ELF::R_HEX_6_PCREL_X);
  else
    addFixup(4u, 0x4, llvm::ELF::R_HEX_B22_PCREL_X);
}

HexagonAbsoluteStub::HexagonAbsoluteStub(const uint8_t *Data, size_t Size,
                                         const_fixup_iterator Begin,
                                         const_fixup_iterator End, size_t Align)
    : Instructions(Data) {
  ThisSize = Size;
  Alignment = Align;
  for (auto it = Begin, ie = End; it != ie; ++it)
    addFixup(**it);
}

HexagonAbsoluteStub::HexagonAbsoluteStub(const uint8_t *Data, size_t Size,
                                         uint32_t Align)
    : StubName("__copy_from"), Instructions(Data) {
  ThisSize = Size;
  Alignment = Align;
}

HexagonAbsoluteStub::~HexagonAbsoluteStub() = default;

bool HexagonAbsoluteStub::isRelocInRange(const Relocation *Reloc,
                                         int64_t TargetAddr, int64_t &Offset,
                                         Module &Module,
                                         const LinkerConfig &Config) const {
  Offset = TargetAddr - Reloc->place(Module, Config) + Reloc->getAddend();
  switch (Reloc->getType()) {
  case llvm::ELF::R_HEX_B22_PCREL:
  case llvm::ELF::R_HEX_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_GD_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_LD_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_B15_PCREL:
  case llvm::ELF::R_HEX_B13_PCREL:
  case llvm::ELF::R_HEX_B9_PCREL: {
    LLVMHexagonRelocInfo Info;
    if (!LLVMHexagonGetRelocationInfo(Reloc->getType(), &Info))
      return false;
    const int64_t Shifted = Offset >> Info.Shift;
    return llvm::isInt<32>(Shifted) &&
           LLVMHexagonVerifyRange(Reloc->getType(),
                                  static_cast<uint32_t>(Shifted));
  }
  default:
    break;
  }
  return true;
}

const std::string &HexagonAbsoluteStub::getName() const { return StubName; }

const uint8_t *HexagonAbsoluteStub::getContent() const {
  return reinterpret_cast<const uint8_t *>(Instructions);
}

size_t HexagonAbsoluteStub::getAlignment() const { return 4u; }

Stub *HexagonAbsoluteStub::clone(InputFile *, Relocation *, eld::IRBuilder *,
                                 const LinkerConfig &Config) {
  std::lock_guard<std::mutex> Guard(Mutex);
  return make<HexagonAbsoluteStub>(Instructions, ThisSize, getFixups().begin(),
                                   getFixups().end(), Alignment);
}

Stub *HexagonAbsoluteStub::clone(InputFile *, Relocation *, Fragment *Frag,
                                 eld::IRBuilder *, const LinkerConfig &Config) {
  if (Frag->getKind() != Fragment::Region) {
    Config.getDiagEngine()->raise(Diag::clone_is_not_supported)
        << Frag->getOwningSection()->getName();
    return nullptr;
  }
  assert(Frag->getKind() == Fragment::Region ||
         Frag->getKind() == Fragment::RegionFragmentEx);
  llvm::StringRef RegionStr = getRegionFromFragment(Frag);
  return make<HexagonAbsoluteStub>((const uint8_t *)RegionStr.data(),
                                   Frag->getSize(), Alignment);
}

uint32_t
HexagonAbsoluteStub::getRealAddend(const Relocation &Reloc,
                                   DiagnosticEngine *DiagEngine) const {
  const Fragment *frag = Reloc.getTargetRef()->getFragment();
  if ((frag->getKind() != Fragment::Region) &&
      (frag->getKind() != Fragment::RegionFragmentEx)) {
    DiagEngine->raise(Diag::addend_not_supported)
        << frag->getOwningSection()->getName();
    return 0;
  }
  llvm::StringRef RegionStr = getRegionFromFragment(frag);
  uint32_t offset = Reloc.getTargetRef()->getOffset();
  assert(offset < frag->getSize() && "Offset is greater than fragment size!");
  const char *start = RegionStr.data();
  const char *RegionAtOffset = start + offset;
  uint32_t MaxInstructionsToCheck = 0;

  while ((RegionAtOffset != start) && (MaxInstructionsToCheck < 4)) {
    uint32_t WordAtRegion = 0;
    std::memcpy(&WordAtRegion, RegionAtOffset - sizeof(uint32_t),
                sizeof(WordAtRegion));
    if (((WordAtRegion & MASK_END_PACKET) == END_OF_PACKET) ||
        ((WordAtRegion & MASK_END_PACKET) == END_OF_DUPLEX))
      break;
    RegionAtOffset -= sizeof(uint32_t);
  }
  return ((start + offset) - RegionAtOffset);
}
