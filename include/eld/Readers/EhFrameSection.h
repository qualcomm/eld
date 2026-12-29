//===- EhFrameSection.h----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_READERS_EHFRAMESECTION_H
#define ELD_READERS_EHFRAMESECTION_H

#include "eld/Fragment/EhFrameFragment.h"
#include "eld/Readers/ELFSection.h"

namespace eld {

class DiagnosticEngine;
class DiagnosticPrinter;
class ELFSection;
class Module;
class Relocation;
class EhFrameSection;
class EhFrameCIE;
class EhFramePiece;
class EhFrameFragment;

class EhFrameSection : public ELFSection {
public:
  EhFrameSection(std::string Name, DiagnosticEngine *DiagEngine, uint32_t Type,
                 uint32_t Flags, uint32_t EntrySize, uint64_t Size);

  static bool classof(const Section *S) {
    return S->getSectionKind() == Section::Kind::EhFrame;
  }

  bool splitEhFrameSection();

  Relocation *getReloc(size_t Offset, size_t Size);

  EhFrameFragment *getEhFrameFragment() const { return FrameFragment; }

  llvm::ArrayRef<uint8_t> getData() const;

  bool createCIEAndFDEFragments(bool DeduplicateCIEs);

  EhFrameCIE *addCie(EhFramePiece &Piece, bool DeduplicateCIEs);

  bool isFdeLive(EhFramePiece &Piece);

  void finishAddingFragments(Module &LinkModule);

private:
  size_t readEhRecordSize(size_t RecordOffset);
  DiagnosticPrinter *getDiagPrinter() const;
  DiagnosticEngine *getDiagEngine() const { return DiagEngine; }
  void setEhFrameFragment(EhFrameFragment *Fragment) {
    FrameFragment = Fragment;
  }
  /// Check that \p Piece is large enough for the address fields (PC start
  /// and PC range) described by the FDE encoding \p Enc of its CIE. Reports
  /// a diagnostic and returns false if the FDE is too small.
  ///
  /// The check is lenient: it only accounts for the data required by the 'R'
  /// augmentation flag of the CIE. The rest of the FDE (augmentation length
  /// and data, CFI instructions, ...) is not validated.
  bool checkFdeAddressFieldsFit(EhFramePiece &Piece, uint8_t Enc,
                                bool Is64Bit) const;

private:
  EhFrameFragment *FrameFragment = nullptr;
  DiagnosticEngine *DiagEngine;
};
} // namespace eld

#endif
