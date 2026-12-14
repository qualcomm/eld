//===- ARMEXIDXFragment.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "ARMEXIDXFragment.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/ARMEHABI.h"
#include "llvm/Support/Endian.h"
#include <cstring>

using namespace eld;

EXIDXPiece EXIDXFragment::getPiece(uint32_t Offset) const {
  ASSERT(getOwningSection(), "EXIDX fragment must have an owning section");
  ASSERT(Offset < getOwningSection()->size(),
         "Exception on .ARM.exidx relocation handling");
  for (const EXIDXPiece &P : Pieces)
    if (P.InputOffset <= Offset && Offset < P.InputOffset + P.Size)
      return P;
  ASSERT(false, "Unable to map relocation to EXIDX piece range");
  return {};
}

uint32_t EXIDXFragment::translateInputOffset(uint32_t InputOffset) const {
  uint32_t OutputOffset = 0;
  for (const EXIDXPiece &P : Pieces) {
    if (P.InputOffset <= InputOffset && InputOffset < P.InputOffset + P.Size)
      return OutputOffset + (InputOffset - P.InputOffset);
    OutputOffset += P.Size;
  }
  ASSERT(false, "Unable to translate EXIDX relocation offset to piece");
  return 0;
}

bool EXIDXFragment::getUnwindWord(const EXIDXPiece &Piece,
                                  uint32_t &Word) const {
  if (Piece.Size != 8)
    return false;
  llvm::StringRef Region = getRegion();
  if (Piece.InputOffset + Piece.Size > Region.size())
    return false;
  Word = llvm::support::endian::read32le(Region.data() + Piece.InputOffset + 4);
  return true;
}

void EXIDXFragment::addDeduplicatedPiece(EXIDXPiece Piece,
                                         const EXIDXFragment *KeptFragment,
                                         uint32_t KeptInputOffset,
                                         uint32_t UnwindWord,
                                         const ResolveInfo *Symbol,
                                         int64_t Addend) {
  DeduplicatedPieces.push_back(
      {Piece, KeptFragment, KeptInputOffset, UnwindWord, Symbol, Addend});
}

uint32_t EXIDXFragment::getRelocationInputOffset(Relocation *R) {
  auto It = RelocationInputOffsets.find(R);
  if (It != RelocationInputOffsets.end())
    return It->second;
  uint32_t Offset = R->targetRef()->offset();
  RelocationInputOffsets.try_emplace(R, Offset);
  return Offset;
}

void EXIDXFragment::removePieces(llvm::ArrayRef<uint32_t> InputOffsets) {
  ELFSection *Section = getOwningSection();
  ASSERT(Section, "EXIDX fragment must have an owning section");

  llvm::SmallDenseSet<uint32_t, 4> RemovedOffsets(InputOffsets.begin(),
                                                  InputOffsets.end());
  Section->removeRelocationsIf([&](Relocation *R) {
    if (!R || !R->targetRef() || R->targetRef()->frag() != this)
      return false;
    const uint32_t Offset = getRelocationInputOffset(R);
    return RemovedOffsets.contains(Offset - Offset % 8);
  });
  llvm::erase_if(Pieces, [&](const EXIDXPiece &Piece) {
    return RemovedOffsets.contains(Piece.InputOffset);
  });
}

void EXIDXFragment::saveInputLayout() {
  inputPieces = Pieces;
  for (Relocation *reloc : getOwningSection()->getRelocations()) {
    if (!reloc || !reloc->targetRef() || reloc->targetRef()->frag() != this)
      continue;
    getRelocationInputOffset(reloc);
    inputRelocations.push_back(reloc);
  }
}

void EXIDXFragment::restoreInputLayout() {
  Pieces = inputPieces;
  DeduplicatedPieces.clear();
  ELFSection *section = getOwningSection();
  section->removeRelocationsIf([&](Relocation *reloc) {
    return reloc && reloc->targetRef() && reloc->targetRef()->frag() == this;
  });
  for (Relocation *reloc : inputRelocations) {
    reloc->targetRef()->setOffset(getRelocationInputOffset(reloc));
    section->addRelocation(reloc);
  }
}

size_t EXIDXFragment::size() const {
  size_t Total = 0;
  for (const EXIDXPiece &P : Pieces)
    Total += P.Size;
  return Total;
}

///   #EXIDX  sec=0x<addr>  sz=0x<size>  n=<npieces>  [<GC>]
///   #P[i]   off=0x<input_offset>  addr=0x<output_addr>  sz=0x<size>  [<GC>]
///   #R      sym=<name>  add=0x<addend>  [<GC>]   (once per reloc in piece)
void EXIDXFragment::dump(llvm::raw_ostream &OS) {
  if (Pieces.empty() && DeduplicatedPieces.empty())
    return;

  ELFSection *S = getOwningSection();
  const bool IsGC = S && (S->isIgnore() || S->isDiscard());
  ELFSection *OutSection = getOutputELFSection();
  const uint64_t SectionAddr = OutSection ? OutSection->addr() : 0;
  const uint64_t FragmentOutputOffset = hasOffset() ? getOffset() : 0;
  const uint64_t FragmentOutputAddr = SectionAddr + FragmentOutputOffset;

  // Fragment header line.
  OS << "#EXIDX";
  OS << "\tsec=0x";
  OS.write_hex(FragmentOutputAddr);
  OS << "\tsz=0x";
  OS.write_hex(size());
  OS << "\tn=" << Pieces.size();
  OS << "\tdedup=" << DeduplicatedPieces.size();
  if (IsGC)
    OS << "\t<GC>";
  OS << "\n";

  uint32_t PieceOutputOffset = 0;
  for (size_t I = 0; I < Pieces.size(); ++I) {
    const EXIDXPiece &Piece = Pieces[I];

    // Per-piece line: input offset, output address, size.
    OS << "#P[" << I << "]";
    OS << "\toff=0x";
    OS.write_hex(Piece.InputOffset);
    OS << "\taddr=0x";
    OS.write_hex(FragmentOutputAddr + PieceOutputOffset);
    OS << "\tsz=0x";
    OS.write_hex(Piece.Size);
    if (IsGC)
      OS << "\t<GC>";
    OS << "\n";

    if (!S)
      continue;

    // Emit one #R line per relocation whose target falls within this piece.
    // Relocations are stored on the owning section; offsets are in
    // piece-layout space after sortEXIDX translates them.
    for (Relocation *R : S->getRelocations()) {
      if (!R || !R->targetRef() || R->targetRef()->isNull())
        continue;
      if (R->targetRef()->frag() != this)
        continue;

      const uint32_t RelInputOffset = getRelocationInputOffset(R);
      if (RelInputOffset < Piece.InputOffset ||
          RelInputOffset >= Piece.InputOffset + Piece.Size)
        continue;

      OS << "#R";
      if (ResolveInfo *Sym = R->symInfo())
        OS << "\tsym=" << Sym->name();
      OS << "\tadd=0x";
      OS.write_hex(R->addend());
      if (IsGC)
        OS << "\t<GC>";
      OS << "\n";
    }
    PieceOutputOffset += Piece.Size;
  }

  for (size_t I = 0; I < DeduplicatedPieces.size(); ++I) {
    const DeduplicatedPiece &Dedup = DeduplicatedPieces[I];
    OS << "#D[" << I << "]";
    OS << "\toff=0x";
    OS.write_hex(Dedup.Piece.InputOffset);
    OS << "\tsz=0x";
    OS.write_hex(Dedup.Piece.Size);
    OS << "\tunwind=0x";
    OS.write_hex(Dedup.UnwindWord);
    if (Dedup.Symbol) {
      OS << "\tsym=" << Dedup.Symbol->name();
      OS << "\tadd=0x";
      OS.write_hex(Dedup.Addend);
    }
    OS << "\tkept=";
    const EXIDXFragment *keptFragment = Dedup.KeptFragment;
    uint32_t keptInputOffset = Dedup.KeptInputOffset;
    // Later layout passes can remove an entry that previously survived.
    while (keptFragment) {
      const auto &deduplicatedPieces = keptFragment->DeduplicatedPieces;
      const auto it = llvm::find_if(
          deduplicatedPieces, [&](const DeduplicatedPiece &piece) {
            return piece.Piece.InputOffset == keptInputOffset;
          });
      if (it == deduplicatedPieces.end())
        break;
      keptFragment = it->KeptFragment;
      keptInputOffset = it->KeptInputOffset;
    }
    const ELFSection *KeptSection =
        keptFragment ? keptFragment->getOutputELFSection() : nullptr;
    if (KeptSection && keptFragment->hasOffset()) {
      const uint64_t KeptAddress =
          KeptSection->addr() + keptFragment->getOffset() +
          keptFragment->translateInputOffset(keptInputOffset);
      OS << "0x";
      OS.write_hex(KeptAddress);
    } else {
      OS << "<unassigned>";
    }
    OS << "\n";
  }
}

eld::Expected<void> EXIDXFragment::emit(MemoryRegion &Mr, Module &M) {
  if (Pieces.empty())
    return {};

  DiagnosticEngine *Diag = M.getConfig().getDiagEngine();
  llvm::StringRef Region = getRegion();
  uint32_t BaseOffset = getOffset(Diag);
  uint32_t OutOffset = 0;
  for (const EXIDXPiece &Piece : Pieces) {
    const uint32_t Begin = Piece.InputOffset;
    const uint32_t PieceSize = Piece.Size;
    ASSERT(Begin + PieceSize <= Region.size(),
           "Invalid EXIDX piece boundaries");
    if (!PieceSize)
      continue;
    std::memcpy(Mr.begin() + BaseOffset + OutOffset, Region.data() + Begin,
                PieceSize);
    OutOffset += PieceSize;
  }
  return {};
}

EXIDXGapFragment::EXIDXGapFragment(ELFSection *section)
    : EXIDXFragment(llvm::StringRef("\0\0\0\0\1\0\0\0", 8), section, 4) {
  addPiece({0, 8});
}

eld::Expected<void> EXIDXGapFragment::emit(MemoryRegion &region,
                                           Module &module) {
  if (!isActive)
    return {};
  DiagnosticEngine *diag = module.getConfig().getDiagEngine();
  uint8_t *buf = region.begin() + getOffset(diag);
  llvm::support::endian::write32le(
      buf, static_cast<uint32_t>(targetAddr - getAddr(diag)) & 0x7fffffff);
  llvm::support::endian::write32le(buf + 4, llvm::ARM::EHABI::EXIDX_CANTUNWIND);
  return {};
}

void EXIDXGapFragment::dump(llvm::raw_ostream &os) {
  if (!isActive)
    return;
  os << "#EXIDX-cantunwind\taddr=0x";
  os.write_hex(getOutputELFSection()->addr() + (hasOffset() ? getOffset() : 0));
  os << "\ttarget=0x";
  os.write_hex(targetAddr);
  os << "\tsz=0x8\n";
}

// EXIDXSentinelFragment

eld::Expected<void> EXIDXSentinelFragment::emit(MemoryRegion &Mr, Module &M) {
  if (!Active)
    return {};
  DiagnosticEngine *Diag = M.getConfig().getDiagEngine();
  uint8_t *Buf = Mr.begin() + getOffset(Diag);
  uint64_t SentinelAddr = getAddr(Diag);
  // PREL31: (target - place) masked to 31 bits.
  int32_t Prel31 = static_cast<int32_t>(TargetAddr - SentinelAddr) & 0x7FFFFFFF;
  llvm::support::endian::write32le(Buf, static_cast<uint32_t>(Prel31));
  llvm::support::endian::write32le(Buf + 4, llvm::ARM::EHABI::EXIDX_CANTUNWIND);
  return {};
}

void EXIDXSentinelFragment::dump(llvm::raw_ostream &OS) {
  if (!Active)
    return;
  ELFSection *OutSection = getOutputELFSection();
  const uint64_t SectionAddr = OutSection ? OutSection->addr() : 0;
  const uint64_t FragAddr = SectionAddr + (hasOffset() ? getOffset() : 0);
  OS << "#EXIDX-sentinel";
  OS << "\taddr=0x";
  OS.write_hex(FragAddr);
  OS << "\tsz=0x8\n";
}
