//===- X86_32Relocator.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
// i386 uses Elf32_Rel records: there is no r_addend field, so the addend is
// read from (and the result is written back into) the relocation's target
// field.
//===----------------------------------------------------------------------===//

#include "X86_32Relocator.h"
#include "X86_32RelocationTable.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/MathExtras.h"

namespace eld {
namespace {

bool isSupportedRelocation(Relocation::Type Type) {
  return Type < x86_32::RelocationTableSize &&
         x86_32::Relocs[Type].Handler != &x86_32::unsupported;
}

bool isGOTBaseRelocation(Relocation::Type Type) {
  return Type == llvm::ELF::R_386_GOTOFF || Type == llvm::ELF::R_386_GOTPC;
}

bool isGOTBaseSymbol(const ResolveInfo *SymInfo) {
  return SymInfo &&
         llvm::StringRef(SymInfo->getNameData()) == "_GLOBAL_OFFSET_TABLE_";
}

// i386 is SHT_REL: the addend is stored in the target field itself, sign
// extended from the width of the field it was read from.
Relocator::DWord getImplicitAddend(const Relocation &RelocToProcess) {
  const x86_32::RelocationDescriptor &Info =
      x86_32::Relocs[RelocToProcess.getType()];
  const unsigned Bits = x86_32::getFieldBits(Info.Width);
  return llvm::SignExtend64(RelocToProcess.getTarget(), Bits) +
         RelocToProcess.getAddend();
}

// Range-check the computed relocation value and, if it fits, encode it into
// the low bits of the relocation's target field.
Relocator::Result applyRelocationValue(Relocation &RelocToProcess,
                                       uint64_t Value,
                                       X86_32Relocator &Parent) {
  const x86_32::RelocationDescriptor &Info =
      x86_32::Relocs[RelocToProcess.getType()];
  const unsigned Bits = x86_32::getFieldBits(Info.Width);
  // ELF32 relocation expressions wrap at 32 bits before narrow-field checks.
  const uint32_t Value32 = static_cast<uint32_t>(Value);
  const int64_t SignedValue = llvm::SignExtend64(Value32, 32);

  switch (Info.Range) {
  case x86_32::RangeCheck::None:
    break;
  case x86_32::RangeCheck::SignedOrUnsigned:
    if (!llvm::isIntN(Bits, SignedValue) &&
        !llvm::isUIntN(Bits, static_cast<uint64_t>(SignedValue))) {
      RelocToProcess.issueSignedOverflow(Parent, Parent.getConfig(),
                                         SignedValue, llvm::minIntN(Bits),
                                         llvm::maxUIntN(Bits));
      return Relocator::Overflow;
    }
    break;
  case x86_32::RangeCheck::Signed:
    if (!llvm::isIntN(Bits, SignedValue)) {
      RelocToProcess.issueSignedOverflow(Parent, Parent.getConfig(),
                                         SignedValue, llvm::minIntN(Bits),
                                         llvm::maxIntN(Bits));
      return Relocator::Overflow;
    }
    break;
  case x86_32::RangeCheck::SignedPC16:
    // Accept a signed 17-bit result for R_386_PC16, tolerating
    // the wraparound that occurs in 16-bit real-mode code, before truncating
    // the value to the 16-bit field.
    if (!llvm::isIntN(17, SignedValue)) {
      RelocToProcess.issueSignedOverflow(Parent, Parent.getConfig(),
                                         SignedValue, llvm::minIntN(17),
                                         llvm::maxIntN(17));
      return Relocator::Overflow;
    }
    break;
  }

  const uint32_t Mask = Bits == 32 ? 0xFFFFFFFFU : (1U << Bits) - 1;
  RelocToProcess.getTarget() =
      (static_cast<uint32_t>(RelocToProcess.getTarget()) & ~Mask) |
      (Value32 & Mask);
  return Relocator::OK;
}

} // namespace

//===--------------------------------------------------------------------===//
// X86_32Relocator
//===--------------------------------------------------------------------===//
X86_32Relocator::X86_32Relocator(X86_32LDBackend &TargetReloc,
                                 LinkerConfig &Config, Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(TargetReloc) {}

bool X86_32Relocator::canIssueUndefRef(ResolveInfo *Sym) {
  // _GLOBAL_OFFSET_TABLE_ is created while GOT-base relocations are scanned
  // in the serial scan phase.
  if (isGOTBaseSymbol(Sym))
    return false;
  return Relocator::canIssueUndefRef(Sym);
}

Relocator::Result
X86_32Relocator::applyRelocation(Relocation &RelocationToProcess) {
  const Relocation::Type Type = RelocationToProcess.getType();
  if (Type >= x86_32::RelocationTableSize)
    return Relocator::Unknown;

  ResolveInfo *SymInfo = RelocationToProcess.getSymInfo();
  if (SymInfo) {
    LDSymbol *OutSymbol = SymInfo->getOutputSymbol();
    if (OutSymbol && OutSymbol->hasFragRef()) {
      ELFSection *Section =
          OutSymbol->getFragRef()->getFragment()->getOwningSection();
      if (Section->isDiscard() || (Section->getOutputSection() &&
                                   Section->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> RelocGuard(RelocationMutex);
        issueUndefRef(RelocationToProcess, *Section->getInputFile(), Section);
        return Relocator::OK;
      }
    }
  }

  return x86_32::Relocs[Type].Handler(RelocationToProcess, *this);
}

bool X86_32Relocator::isRelocSupported(const Relocation &Reloc) const {
  return isSupportedRelocation(Reloc.getType()) &&
         (!isGOTBaseSymbol(Reloc.getSymInfo()) ||
          isGOTBaseRelocation(Reloc.getType()));
}

bool X86_32Relocator::needsSerialScan(const Relocation &Reloc,
                                      const ELFSection &) const {
  return isGOTBaseRelocation(Reloc.getType());
}

void X86_32Relocator::scanDeferredRelocation(InputFile &, Relocation &Reloc,
                                             ELFSection &, CopyRelocs &) {
  if (isGOTBaseRelocation(Reloc.getType()))
    getTarget().ensureGOTBaseRelocations();
}

const char *X86_32Relocator::getName(Relocation::Type RelocType) const {
  if (RelocType >= x86_32::RelocationTableSize ||
      !x86_32::Relocs[RelocType].Name)
    return "INVALID_RELOC";
  return x86_32::Relocs[RelocType].Name;
}

Relocation::Size X86_32Relocator::getSize(Relocation::Type RelocType) const {
  if (RelocType >= x86_32::RelocationTableSize)
    return 0;
  return x86_32::getFieldBits(x86_32::Relocs[RelocType].Width);
}

uint32_t X86_32Relocator::getNumRelocs() const {
  return x86_32::RelocationTableSize;
}

//===--------------------------------------------------------------------===//
// Relocation handlers
//===--------------------------------------------------------------------===//
namespace x86_32 {

Relocator::Result none(Relocation &, X86_32Relocator &) {
  return Relocator::OK;
}

// R_386_8, R_386_16, R_386_32: S + A.
Relocator::Result relocAbs(Relocation &RelocToProcess,
                           X86_32Relocator &TargetReloc) {
  Relocator::Address Symbol =
      RelocToProcess.symValue(TargetReloc.getModule(), TargetReloc.getConfig());
  const Relocator::DWord Addend = getImplicitAddend(RelocToProcess);
  ResolveInfo *SymInfo = RelocToProcess.getSymInfo();

  // A weak undefined symbol has value zero in a static executable.
  if (SymInfo && SymInfo->isWeakUndef() &&
      TargetReloc.getConfig().isNonPIEExecutable())
    Symbol = 0;

  return applyRelocationValue(RelocToProcess, Symbol + Addend, TargetReloc);
}

// R_386_PC8, R_386_PC16, R_386_PC32: S + A - P.
Relocator::Result relocPCRel(Relocation &RelocToProcess,
                             X86_32Relocator &TargetReloc) {
  const Relocator::Address Symbol =
      RelocToProcess.symValue(TargetReloc.getModule(), TargetReloc.getConfig());
  const Relocator::DWord Addend = getImplicitAddend(RelocToProcess);
  const Relocator::Address Place =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());

  return applyRelocationValue(RelocToProcess, Symbol + Addend - Place,
                              TargetReloc);
}

// R_386_GOTOFF: S + A - GOT.
Relocator::Result relocGOTOFF(Relocation &RelocToProcess,
                              X86_32Relocator &TargetReloc) {
  const Relocator::Address Symbol =
      RelocToProcess.symValue(TargetReloc.getModule(), TargetReloc.getConfig());
  const Relocator::DWord Addend = getImplicitAddend(RelocToProcess);
  const Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();

  return applyRelocationValue(RelocToProcess, Symbol + Addend - GOT,
                              TargetReloc);
}

// R_386_GOTPC: GOT + A - P.
Relocator::Result relocGOTPC(Relocation &RelocToProcess,
                             X86_32Relocator &TargetReloc) {
  const Relocator::DWord Addend = getImplicitAddend(RelocToProcess);
  const Relocator::Address Place =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());
  const Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();

  return applyRelocationValue(RelocToProcess, GOT + Addend - Place,
                              TargetReloc);
}

Relocator::Result unsupported(Relocation &, X86_32Relocator &) {
  return Relocator::Unsupport;
}

} // namespace x86_32
} // namespace eld
