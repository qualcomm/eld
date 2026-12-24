//===- EhFrameSection.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Fragment/EhFrameFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Readers/EhFrameSection.h"
#include "eld/Readers/Relocation.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/Support/Endian.h"

using namespace eld;

namespace {
// CIE records are uniquified by their contents and personality functions
llvm::DenseMap<std::pair<llvm::ArrayRef<uint8_t>, ResolveInfo *>, EhFrameCIE *>
    CieMap;
} // namespace

EhFrameSection::EhFrameSection(std::string Name, DiagnosticEngine *DiagEngine,
                               uint32_t Type, uint32_t Flags,
                               uint32_t EntrySize, uint64_t Size)
    : ELFSection(Section::Kind::EhFrame, LinkerSectionKind::EhFrame, Name,
                 Flags, EntrySize, /*AddrAlign=*/0, Type, /*Info=*/0,
                 /*Link=*/nullptr, Size, /*PAddr=*/0),
      DiagEngine(DiagEngine) {}

size_t EhFrameSection::readEhRecordSize(size_t RecordOffset) {
  llvm::ArrayRef<uint8_t> RecordData = getData().slice(RecordOffset);

  if (RecordData.size() < 4) {
    getDiagEngine()->raise(Diag::eh_frame_read_error)
        << "CIE/FDE too small" << getInputFile()->getInput()->decoratedPath();
    return -1;
  }

  // First 4 bytes of CIE/FDE is the size of the record.
  // If it is 0xFFFFFFFF, the next 8 bytes contain the size instead,
  // but we do not support that format yet.
  uint64_t PayloadSize = llvm::support::endian::read32le(RecordData.data());
  if (PayloadSize == UINT32_MAX) {
    getDiagEngine()->raise(Diag::eh_frame_read_error)
        << "CIE/FDE too large" << getInputFile()->getInput()->decoratedPath();
    return -1;
  }
  uint64_t RecordSize = PayloadSize + 4;
  if (RecordSize > RecordData.size()) {
    getDiagEngine()->raise(Diag::eh_frame_read_error)
        << "CIE/FDE ends past the end of the section"
        << getInputFile()->getInput()->decoratedPath();
    return -1;
  }
  return RecordSize;
}

bool EhFrameSection::splitEhFrameSection() {
  if (!getSize())
    return true;

  if (!getEhFrameFragment()) {
    if (Fragments.empty())
      return false;
    assert(Fragments.front()->getKind() == Fragment::Type::Region &&
           "EhFrameSection must start with a Region-like fragment");
    setEhFrameFragment(static_cast<EhFrameFragment *>(Fragments.front()));
    Fragments.clear();
  }

  EhFrameFragment *Frame = getEhFrameFragment();
  if (!Frame)
    return false;

  llvm::StringRef Region = Frame->getRegion();
  for (size_t Off = 0, End = Region.size(); Off != End;) {
    size_t Size = readEhRecordSize(Off);
    if (Size == (size_t)-1)
      return false;

    Relocation *Reloc = getReloc(Off, Size);
    Frame->addPiece(Off, Size, Reloc);
    if (Reloc && getDiagPrinter()->isVerbose())
      getDiagEngine()->raise(Diag::verbose_ehframe)
          << Reloc->getSymInfo()->getNameData() << Off << Size;
    // The empty record is the end marker.
    if (Size == 4)
      break;
    Off += Size;
  }
  return true;
}

Relocation *EhFrameSection::getReloc(size_t Offset, size_t Size) {
  for (Relocation *Reloc : Relocations) {
    if (Reloc->getOffset() < Offset)
      continue;
    if (Reloc->getOffset() < Offset + Size)
      return Reloc;
  }
  return nullptr;
}

bool EhFrameSection::createCIEAndFDEFragments() {
  llvm::DenseMap<size_t, EhFrameCIE *> OffsetToCie;
  EhFrameFragment *Frame = getEhFrameFragment();
  if (!Frame)
    return true;
  llvm::StringRef Region = Frame->getRegion();
  for (auto &Piece : Frame->getPieces()) {
    if (Piece.getSize() == 4)
      return true;
    size_t Offset = Piece.getOffset();
    uint32_t ID =
        llvm::support::endian::read32le(Piece.getData(Region).data() + 4);
    if (ID == 0) {
      OffsetToCie[Offset] = addCie(Piece);
      continue;
    }

    uint32_t CieOffset = Offset + 4 - ID;
    EhFrameCIE *Cie = OffsetToCie[CieOffset];
    if (!Cie) {
      getDiagEngine()->raise(Diag::eh_frame_read_error)
          << "Invalid CIE Reference"
          << getInputFile()->getInput()->decoratedPath();
      return false;
    }

    if (!isFdeLive(Piece)) {
      if (Piece.getRelocation() && getDiagPrinter()->isVerbose())
        getDiagEngine()->raise(Diag::verbose_ehframe_remove_fde)
            << std::string("Removing FDE entry for ") +
                   Piece.getRelocation()->getSymInfo()->getNameData();
      continue;
    }

    if (getDiagPrinter()->isVerbose())
      getDiagEngine()->raise(Diag::verbose_ehframe_read_fde)
          << "Reading FDE of size " + std::to_string(Piece.getSize());
    Cie->appendFDE(make<eld::FDEPiece>(Piece));
  }
  return true;
}

EhFrameCIE *EhFrameSection::addCie(EhFramePiece &Piece) {
  ResolveInfo *Symbol = nullptr;
  if (const Relocation *Reloc = Piece.getRelocation())
    Symbol = Reloc->getSymInfo();
  EhFrameFragment *Frame = getEhFrameFragment();
  EhFrameCIE *Cie = CieMap[{Piece.getData(Frame->getRegion()), Symbol}];
  if (!Cie) {
    if (getDiagPrinter()->isVerbose())
      getDiagEngine()->raise(Diag::verbose_ehframe_read_cie)
          << "Reading CIE of size " + std::to_string(Piece.getSize());
    Cie = make<eld::EhFrameCIE>(Piece);
    Frame->getCIEs().push_back(Cie);
  }
  return Cie;
}

// Handle fake eh_frame sections.
void EhFrameSection::finishAddingFragments(Module &LinkModule) {
  if (!getSize()) {
    setKind(LinkerSectionKind::Regular);
    return;
  }
  EhFrameFragment *Frame = getEhFrameFragment();
  if (Frame->getCIEs().empty()) {
    setKind(LinkerSectionKind::Regular);
    Fragments.push_back(Frame);
    if (LayoutInfo *Layout = LinkModule.getLayoutInfo())
      Layout->recordFragment(getInputFile(), this, Frame);
    return;
  }
  if (LayoutInfo *Layout = LinkModule.getLayoutInfo())
    Layout->recordFragment(getInputFile(), this, Frame);
  Fragments.push_back(Frame);
}

bool EhFrameSection::isFdeLive(EhFramePiece &Piece) {
  Relocation *Reloc = Piece.getRelocation();
  if (!Reloc)
    return false;
  ResolveInfo *symInfo = Reloc->getSymInfo();
  if (!symInfo->getOutputSymbol()->hasFragRef())
    return false;
  if (Reloc->getTargetRef()->getFragment()->getOwningSection()->isIgnore())
    return false;
  if (Reloc->getTargetRef()->getFragment()->getOwningSection()->isDiscard())
    return false;
  if (symInfo->getOutputSymbol()->shouldIgnore())
    return false;
  if (symInfo->getOutputSymbol()->getFragRef()->isDiscard())
    return false;
  if (symInfo->getOutputSymbol()->getFragRef()->getFragment() &&
      symInfo->getOwningSection()->isIgnore())
    return false;
  return true;
}

llvm::ArrayRef<uint8_t> EhFrameSection::getData() const {
  const EhFrameFragment *Frame = getEhFrameFragment();
  assert(Frame && "EhFrame fragment must be initialized");
  llvm::StringRef Region = Frame->getRegion();
  return llvm::ArrayRef<uint8_t>(
      reinterpret_cast<const uint8_t *>(Region.data()), Region.size());
}

DiagnosticPrinter *EhFrameSection::getDiagPrinter() const {
  return getDiagEngine()->getPrinter();
}
