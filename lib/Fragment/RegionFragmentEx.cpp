//===- RegionFragmentEx.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include <cassert>

using namespace eld;

//===----------------------------------------------------------------------===//
// RegionFragmentEx
//===----------------------------------------------------------------------===//
RegionFragmentEx::RegionFragmentEx(const char *Buf, size_t Sz, ELFSection *O,
                                   uint32_t Align)
    : Fragment(Fragment::Type::RegionFragmentEx, O, Align), Data(Buf),
      Size(Sz) {}

RegionFragmentEx::~RegionFragmentEx() {}

bool RegionFragmentEx::replaceInstruction(uint32_t Offset, Relocation *Reloc,
                                          uint8_t *Instr, uint8_t Size) {
  std::memcpy((void *)(Data + Offset), Instr, Size);
  return true;
}

size_t RegionFragmentEx::size() const { return Size - Plan.totalShift(); }

eld::Expected<void> RegionFragmentEx::emit(MemoryRegion &Mr, Module &M) {
  uint8_t *Out = Mr.begin() + getOffset(M.getConfig().getDiagEngine());
  memcpy(Out, getRegion().begin(), Size);
  return {};
}

void RegionFragmentEx::copyData(void *PDest, uint32_t PNBytes,
                                uint64_t POffset) const {
  std::memcpy(PDest, this->getRegion().begin() + POffset, PNBytes);
}

void RegionFragmentEx::addSymbol(ResolveInfo *R) { Symbols.push_back(R); }

bool RegionFragmentEx::hasNonMappingSymbolInRange(uint64_t Begin,
                                                  uint64_t End) const {
  for (ResolveInfo *Info : Symbols) {
    LDSymbol *Sym = Info->outSymbol();
    if (!Sym)
      continue;
    llvm::StringRef Name = Sym->str();
    // Older assemblers append suffixes such as .1 to distinguish mapping
    // symbols with otherwise identical names.
    bool IsMappingSymbol = Sym->binding() == ResolveInfo::Local &&
                           Sym->type() == ResolveInfo::NoType &&
                           (Name.starts_with("$a") || Name.starts_with("$d") ||
                            Name.starts_with("$t") || Name.starts_with("$x"));
    if (IsMappingSymbol)
      continue;
    FragmentRef *Ref = Sym->fragRef();
    if (!Ref || Ref->frag() != this)
      continue;
    uint64_t Offset = Ref->offset();
    if (Begin <= Offset && Offset < End)
      return true;
  }
  return false;
}

void RegionFragmentEx::addRequiredNops(uint32_t Offset, uint32_t NumNopsToAdd) {
  uint32_t I = 0;
  uint32_t NOP = 0x13;
  unsigned short CNOP = 0x1;
  for (I = 0; I < (NumNopsToAdd & -4); I += 4)
    std::memcpy((void *)(Data + Offset + I), &NOP, sizeof(NOP));
  if (NumNopsToAdd % 4)
    std::memcpy((void *)(Data + Offset + I), &CNOP, sizeof(CNOP));
}

void RegionFragmentEx::recordDelete(Relocation *Reloc, uint32_t DeleteOffset,
                                    uint32_t DeleteBytes, uint32_t NopBytes) {
  RelaxEdit E(Reloc, DeleteOffset, DeleteOffset, DeleteBytes, NopBytes);
  Plan.addEdit(E);
}

void RegionFragmentEx::attachDecision(Relocation *Reloc,
                                      Relocation::Type NewType,
                                      std::optional<Relocation::DWord> NewInstr,
                                      uint32_t InstrOffset,
                                      uint8_t NewInstrSize) {
  RelaxEdit *E = Plan.find(Reloc);
  assert(E && "attachDecision requires an edit already recorded for Reloc");
  E->NewType = NewType;
  if (NewInstr) {
    E->OrigOffset = InstrOffset;
    E->NewInstr = NewInstr;
    E->NewInstrSize = NewInstrSize;
  }
}

void RegionFragmentEx::recordRewrite(
    Relocation *Reloc, uint32_t InstrOffset, Relocation::Type NewType,
    Relocation::DWord NewInstr, uint8_t NewInstrSize,
    std::optional<Relocation::Address> NewAddend) {
  RelaxEdit E(Reloc, InstrOffset, InstrOffset, 0, 0, NewType, NewInstr,
              NewInstrSize, NewAddend);
  Plan.addEdit(E);
}

void RegionFragmentEx::dropEdit(const Relocation *Reloc) {
  Plan.removeEdit(Reloc);
}

void RegionFragmentEx::commitRelaxEdits() {
  if (Plan.empty())
    return;

  // Encode before compacting, while OrigOffset still addresses the
  // untouched buffer. Relocation::target() is a separate cache from these
  // bytes, so it needs updating too.
  for (const RelaxEdit &E : Plan.edits()) {
    if (!E.Active)
      continue;
    if (E.NewInstr) {
      std::memcpy((void *)(Data + E.OrigOffset), &*E.NewInstr, E.NewInstrSize);
      E.Reloc->setTargetData(*E.NewInstr);
    }
  }

  size_t OrigSize = Size;

  for (auto &Reloc : getOwningSection()->getRelocations()) {
    FragmentRef *Ref = Reloc->targetRef();
    FragmentRef::Offset Off = Ref->offset();
    if (Off < OrigSize) {
      uint32_t Shift = Plan.shiftAt(Off);
      if (Shift)
        Ref->setOffset(Off - Shift);
    }
  }

  for (ResolveInfo *Info : Symbols) {
    LDSymbol *Sym = Info->outSymbol();
    FragmentRef *Ref = Sym->fragRef();
    FragmentRef::Offset Off = Ref->offset();
    uint32_t StartShift = 0;
    if (!Info->isSection()) {
      // Plan offsets refer to the original buffer. Map both original symbol
      // boundaries so each deletion contributes to the new size.
      StartShift = Plan.shiftAt(Off);
      FragmentRef::Offset End = Off + Sym->size();
      uint32_t EndShift = Plan.shiftAt(End);
      Sym->setSize((End - EndShift) - (Off - StartShift));
    } else if (Off <= OrigSize) {
      StartShift = Plan.shiftAt(Off);
    }
    // Apply the same mapping to the symbol's start offset.
    if (Off <= OrigSize && StartShift)
      Ref->setOffset(Off - StartShift);
  }

  // One forward walk instead of one memmove per edit.
  uint32_t Dst = 0;
  uint32_t Src = 0;
  for (const RelaxEdit &E : Plan.edits()) {
    if (!E.Active)
      continue;
    std::memmove((void *)(Data + Dst), (void *)(Data + Src),
                 E.DeleteOffset - Src);
    Dst += E.DeleteOffset - Src;
    Src = E.DeleteOffset + E.DeleteBytes;
  }
  std::memmove((void *)(Data + Dst), (void *)(Data + Src), OrigSize - Src);
  Size = OrigSize - Plan.totalShift();

  for (const RelaxEdit &E : Plan.edits()) {
    if (!E.Active)
      continue;
    if (E.NewType)
      E.Reloc->setType(*E.NewType);
    if (E.NewAddend)
      E.Reloc->setAddend(*E.NewAddend);
  }

  Plan.clear();
}
