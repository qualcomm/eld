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

#include "eld/Readers/EhFrameSection.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Fragment/EhFrameFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Readers/Relocation.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/BinaryFormat/Dwarf.h"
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

bool EhFrameSection::createCIEAndFDEFragments(bool DeduplicateCIEs) {
  llvm::DenseMap<size_t, EhFrameCIE *> OffsetToCie;
  EhFrameFragment *Frame = getEhFrameFragment();
  if (!Frame)
    return true;
  auto *ObjFile = llvm::dyn_cast_or_null<ELFObjectFile>(getInputFile());
  bool Is64Bit = ObjFile && ObjFile->is64bit();
  // Cache the FDE encoding per CIE so that each CIE is parsed only once.
  // Keyed by the CIE offset in this input section, as the canonical CIE may
  // belong to a different input fragment.
  llvm::DenseMap<size_t, EhFramePiece *> OffsetToCiePiece;
  llvm::DenseMap<size_t, uint8_t> CieEncodings;
  llvm::StringRef Region = Frame->getRegion();
  for (auto &Piece : Frame->getPieces()) {
    if (Piece.getSize() == 4)
      return true;
    size_t Offset = Piece.getOffset();
    uint32_t ID =
        llvm::support::endian::read32le(Piece.getData(Region).data() + 4);
    if (ID == 0) {
      OffsetToCie[Offset] = addCie(Piece, DeduplicateCIEs);
      OffsetToCiePiece[Offset] = &Piece;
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

    auto Encoding = CieEncodings.find(CieOffset);
    if (Encoding == CieEncodings.end()) {
      EhFramePiece *CiePiece = OffsetToCiePiece.lookup(CieOffset);
      assert(CiePiece && "CIE piece must exist for a valid CIE reference");
      uint8_t CieEncoding = CiePiece->getFdeEncoding(
          Region, Is64Bit, getDiagEngine(), *Frame->getOwningSection());
      Encoding = CieEncodings.insert({CieOffset, CieEncoding}).first;
    }
    if (!checkFdeAddressFieldsFit(Piece, Encoding->second, Is64Bit))
      return false;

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
    Cie->appendFDE(make<eld::FDEPiece>(Piece, *Frame));
  }
  return true;
}

bool EhFrameSection::checkFdeAddressFieldsFit(EhFramePiece &Piece, uint8_t Enc,
                                              bool Is64Bit) const {
  // 4-byte record length and 4-byte CIE pointer are always present.
  size_t RequiredSize = 8;
  // DW_EH_PE_aligned is an application, not a value format: the value is
  // padded to an address boundary, so its size is not described by the low
  // nibble. ELD does not support it (see skipAugP), so skip the
  // address fields instead of assuming DW_EH_PE_absptr.
  if (Enc != llvm::dwarf::DW_EH_PE_omit &&
      (Enc & 0xf0) != llvm::dwarf::DW_EH_PE_aligned) {
    size_t FieldSize = Piece.getAugPSize(Enc, Is64Bit, getDiagEngine());
    // Unknown encodings are diagnosed when creating .eh_frame_hdr.
    if (FieldSize)
      RequiredSize += 2 * FieldSize;
  }
  if (Piece.getSize() >= RequiredSize)
    return true;
  getDiagEngine()->raise(Diag::eh_frame_read_error)
      << "FDE is too small for the address encoding of its CIE"
      << getInputFile()->getInput()->decoratedPath();
  return false;
}

EhFrameCIE *EhFrameSection::addCie(EhFramePiece &Piece, bool DeduplicateCIEs) {
  ResolveInfo *Symbol = nullptr;
  if (const Relocation *Reloc = Piece.getRelocation())
    Symbol = Reloc->getSymInfo();
  EhFrameFragment *Frame = getEhFrameFragment();
  auto Key = std::make_pair(Piece.getData(Frame->getRegion()), Symbol);
  EhFrameCIE *Cie = nullptr;
  if (DeduplicateCIEs)
    Cie = CieMap[Key];
  if (!Cie) {
    if (getDiagPrinter()->isVerbose())
      getDiagEngine()->raise(Diag::verbose_ehframe_read_cie)
          << "Reading CIE of size " + std::to_string(Piece.getSize());
    Cie = make<eld::EhFrameCIE>(Piece);
    Frame->getCIEs().push_back(Cie);
    if (DeduplicateCIEs)
      CieMap[Key] = Cie;
  } else {
    Cie->addMergedCIE(Piece);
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
