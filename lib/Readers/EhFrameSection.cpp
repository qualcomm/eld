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
#include "eld/Input/ELFObjectFile.h"
#include "eld/Readers/EhFrameSection.h"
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

EhFrameSection::EhFrameSection(std::string Name, DiagnosticEngine *E,
                               uint32_t Type, uint32_t Flags, uint32_t EntSize,
                               uint64_t Size)
    : ELFSection(Section::Kind::EhFrame, LinkerSectionKind::EhFrame, Name,
                 Flags, EntSize, /*AddrAlign=*/0, Type, /*Info=*/0,
                 /*Link=*/nullptr, Size, /*PAddr=*/0),
      m_DiagEngine(E) {}

size_t EhFrameSection::readEhRecordSize(size_t Off) {
  llvm::ArrayRef<uint8_t> SectionData = getData();
  llvm::ArrayRef<uint8_t> D = SectionData.slice(Off);

  if (D.size() < 4) {
    m_DiagEngine->raise(Diag::eh_frame_read_error)
        << "CIE/FDE too small" << getInputFile()->getInput()->decoratedPath();
    return -1;
  }

  // First 4 bytes of CIE/FDE is the size of the record.
  // If it is 0xFFFFFFFF, the next 8 bytes contain the size instead,
  // but we do not support that format yet.
  uint64_t V = llvm::support::endian::read32le(D.data());
  if (V == UINT32_MAX) {
    m_DiagEngine->raise(Diag::eh_frame_read_error)
        << "CIE/FDE too large" << getInputFile()->getInput()->decoratedPath();
    return -1;
  }
  uint64_t Size = V + 4;
  if (Size > D.size()) {
    m_DiagEngine->raise(Diag::eh_frame_read_error)
        << "CIE/FDE ends past the end of the section"
        << getInputFile()->getInput()->decoratedPath();
    return -1;
  }
  return Size;
}

bool EhFrameSection::splitEhFrameSection() {
  if (!size())
    return true;

  if (m_EhFrame == nullptr) {
    if (Fragments.empty())
      return false;
    assert(Fragments.front()->getKind() == Fragment::Type::Region &&
           "EhFrameSection must start with a Region-like fragment");
    m_EhFrame = static_cast<eld::EhFrameFragment *>(Fragments.front());
    Fragments.clear();
  }

  if (!m_EhFrame)
    return false;

  llvm::StringRef Region = m_EhFrame->getRegion();
  for (size_t Off = 0, End = Region.size(); Off != End;) {
    size_t Size = readEhRecordSize(Off);
    if (Size == (size_t)-1)
      return false;

    Relocation *Reloc = getReloc(Off, Size);
    m_EhFrame->addPiece(Off, Size, Reloc);
    if (Reloc && getDiagPrinter()->isVerbose())
      m_DiagEngine->raise(Diag::verbose_ehframe)
          << Reloc->symInfo()->name() << Off << Size;
    // The empty record is the end marker.
    if (Size == 4)
      break;
    Off += Size;
  }
  return true;
}

Relocation *EhFrameSection::getReloc(size_t Off, size_t Size) {
  for (auto &R : Relocations) {
    if (R->getOffset() < Off)
      continue;
    if (R->getOffset() < Off + Size)
      return R;
  }
  return nullptr;
}

bool EhFrameSection::createCIEAndFDEFragments() {
  llvm::DenseMap<size_t, EhFrameCIE *> OffsetToCie;
  if (!m_EhFrame)
    return true;
  auto *ObjFile = llvm::dyn_cast_or_null<ELFObjectFile>(getInputFile());
  bool Is64Bit = ObjFile && ObjFile->is64bit();
  // Cache the FDE encoding per CIE so that each CIE is parsed only once.
  llvm::DenseMap<EhFrameCIE *, uint8_t> CieEncodings;
  llvm::StringRef Region = m_EhFrame->getRegion();
  for (auto &Piece : m_EhFrame->getPieces()) {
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
      m_DiagEngine->raise(Diag::eh_frame_read_error)
          << "Invalid CIE Reference"
          << getInputFile()->getInput()->decoratedPath();
      return false;
    }

    auto Encoding = CieEncodings.find(Cie);
    if (Encoding == CieEncodings.end())
      Encoding = CieEncodings
                     .insert({Cie, Cie->getFdeEncoding(*m_EhFrame, Is64Bit,
                                                       m_DiagEngine)})
                     .first;
    if (!checkFdeSize(Piece, Encoding->second, Is64Bit))
      return false;

    if (!isFdeLive(Piece)) {
      if (Piece.getRelocation() && getDiagPrinter()->isVerbose())
        m_DiagEngine->raise(Diag::verbose_ehframe_remove_fde)
            << std::string("Removing FDE entry for ") +
                   Piece.getRelocation()->symInfo()->name();
      continue;
    }

    if (getDiagPrinter()->isVerbose())
      m_DiagEngine->raise(Diag::verbose_ehframe_read_fde)
          << "Reading FDE of size " + std::to_string(Piece.getSize());
    Cie->appendFDE(make<eld::FDEPiece>(Piece));
  }
  return true;
}

bool EhFrameSection::checkFdeSize(EhFramePiece &Piece, uint8_t Enc,
                                  bool Is64Bit) {
  // 4-byte record length and 4-byte CIE pointer are always present.
  size_t RequiredSize = 8;
  // DW_EH_PE_aligned is an application, not a value format: the value is
  // padded to an address boundary, so its size is not described by the low
  // nibble. ELD does not support it (see skipAugP), so skip the
  // address fields instead of assuming DW_EH_PE_absptr.
  if (Enc != llvm::dwarf::DW_EH_PE_omit &&
      (Enc & 0xf0) != llvm::dwarf::DW_EH_PE_aligned) {
    size_t FieldSize = Piece.getAugPSize(Enc, Is64Bit, m_DiagEngine);
    // Unknown encodings are diagnosed when creating .eh_frame_hdr.
    if (FieldSize)
      RequiredSize += 2 * FieldSize;
  }
  if (Piece.getSize() >= RequiredSize)
    return true;
  m_DiagEngine->raise(Diag::eh_frame_read_error)
      << "FDE is too small for the address encoding of its CIE"
      << getInputFile()->getInput()->decoratedPath();
  return false;
}

EhFrameCIE *EhFrameSection::addCie(EhFramePiece &P) {
  ResolveInfo *R = nullptr;
  if (P.getRelocation())
    R = P.getRelocation()->symInfo();
  EhFrameCIE *E = CieMap[{P.getData(m_EhFrame->getRegion()), R}];
  if (!E) {
    if (getDiagPrinter()->isVerbose())
      m_DiagEngine->raise(Diag::verbose_ehframe_read_cie)
          << "Reading CIE of size " + std::to_string(P.getSize());
    E = make<eld::EhFrameCIE>(P);
    m_EhFrame->getCIEs().push_back(E);
  }
  return E;
}

// Handle fake eh_frame sections.
void EhFrameSection::finishAddingFragments(Module &ThisModule) {
  if (!size()) {
    setKind(LinkerSectionKind::Regular);
    return;
  }
  if (m_EhFrame->getCIEs().empty()) {
    setKind(LinkerSectionKind::Regular);
    Fragments.push_back(m_EhFrame);
    if (ThisModule.getLayoutInfo())
      ThisModule.getLayoutInfo()->recordFragment(getInputFile(), this, m_EhFrame);
    return;
  }
  if (ThisModule.getLayoutInfo())
    ThisModule.getLayoutInfo()->recordFragment(getInputFile(), this, m_EhFrame);
  Fragments.push_back(m_EhFrame);
}

bool EhFrameSection::isFdeLive(EhFramePiece &P) {
  Relocation *R = P.getRelocation();
  if (!R)
    return false;
  ResolveInfo *symInfo = R->symInfo();
  if (!symInfo->outSymbol()->hasFragRef())
    return false;
  if (R->targetRef()->frag()->getOwningSection()->isIgnore())
    return false;
  if (R->targetRef()->frag()->getOwningSection()->isDiscard())
    return false;
  if (symInfo->outSymbol()->shouldIgnore())
    return false;
  if (symInfo->outSymbol()->fragRef()->isDiscard())
    return false;
  if (symInfo->outSymbol()->fragRef()->frag() &&
      symInfo->getOwningSection()->isIgnore())
    return false;
  return true;
}

llvm::ArrayRef<uint8_t> EhFrameSection::getData() const {
  assert(m_EhFrame && "EhFrame fragment must be initialized");
  llvm::StringRef Region = m_EhFrame->getRegion();
  return llvm::ArrayRef<uint8_t>(
      reinterpret_cast<const uint8_t *>(Region.data()), Region.size());
}

DiagnosticPrinter *EhFrameSection::getDiagPrinter() {
  return m_DiagEngine->getPrinter();
}
