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

private:
  EhFrameFragment *FrameFragment = nullptr;
  DiagnosticEngine *DiagEngine;
};
} // namespace eld

#endif
