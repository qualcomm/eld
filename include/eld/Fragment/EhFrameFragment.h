//===- EhFrameFragment.h---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_FRAGMENT_EHFRAMEFRAGMENT_H
#define ELD_FRAGMENT_EHFRAMEFRAGMENT_H

#include "eld/Fragment/RegionFragment.h"
#include "llvm/ADT/ArrayRef.h"
#include <string>
#include <vector>

namespace eld {

class DiagnosticEngine;
class EhFrameFragment;
class ELFSection;
class FDEPiece;
class LinkerConfig;
class Relocation;

class EhFramePiece {
public:
  EhFramePiece(size_t Off, size_t Sz, Relocation *R)
      : InputOffset(Off), ThisSize(Sz), FrameRelocation(R) {}

  size_t getSize() const { return ThisSize; }

  size_t getOffset() const { return InputOffset; }

  bool hasOutputOffset() const { return OutputOffset != (size_t)-1; };

  size_t getOutputOffset() const { return OutputOffset; }

  void setOutputOffset(size_t Off) { OutputOffset = Off; }

  Relocation *getRelocation() const { return FrameRelocation; }

  llvm::ArrayRef<uint8_t> getData(llvm::StringRef Region) const;

  uint8_t readByte(DiagnosticEngine *DiagEngine, const ELFSection &S);

  void skipBytes(size_t Count, DiagnosticEngine *DiagEngine,
                 const ELFSection &S);

  llvm::StringRef readString(DiagnosticEngine *DiagEngine, const ELFSection &S);

  void skipLeb128(DiagnosticEngine *DiagEngine, const ELFSection &S);

  size_t getAugPSize(unsigned Enc, bool Is64Bit, DiagnosticEngine *DiagEngine);

  void skipAugP(bool Is64Bit, DiagnosticEngine *DiagEngine,
                const ELFSection &S);

  uint8_t getFdeEncoding(llvm::StringRef Region, bool Is64Bit,
                         DiagnosticEngine *DiagEngine, const ELFSection &S);

private:
  llvm::ArrayRef<uint8_t> D;
  size_t InputOffset = 0;
  size_t OutputOffset = -1;
  size_t ThisSize = 0;
  Relocation *FrameRelocation = nullptr;
};

class EhFrameCIE {
public:
  explicit EhFrameCIE(EhFramePiece &P) : CIE(P) {}

  const std::string getName() const { return "CIE"; }

  size_t getSize() const;

  EhFramePiece &getCIE() { return CIE; }

  const EhFramePiece &getCIE() const { return CIE; }

  llvm::ArrayRef<uint8_t> getContent(const EhFrameFragment &F) const;

  eld::Expected<void> emit(MemoryRegion &Mr, uint32_t CieOff,
                           const EhFrameFragment &F);

  void dump(llvm::raw_ostream &OS) {}

  void appendFDE(FDEPiece *F) { FDEs.push_back(F); }

  const std::vector<FDEPiece *> &getFDEs() const { return FDEs; }

  void addMergedCIE(EhFramePiece &Piece) { MergedCIEs.push_back(&Piece); }

  void setOffset(uint32_t CieOff);

  size_t getNumFDE() const { return FDEs.size(); }

  uint8_t getFdeEncoding(const EhFrameFragment &F, bool Is64Bit,
                         DiagnosticEngine *DiagEngine);

private:
  EhFramePiece &CIE;
  std::vector<FDEPiece *> FDEs;
  std::vector<EhFramePiece *> MergedCIEs;
};

class EhFrameFragment : public RegionFragment {
public:
  EhFrameFragment(llvm::StringRef Region, ELFSection *Section,
                  uint32_t Align = 1)
      : RegionFragment(Region, Section, Fragment::Type::Region, Align) {}

  EhFramePiece &addPiece(size_t Offset, size_t RecordSize, Relocation *Reloc);

  std::vector<EhFramePiece> &getPieces() { return Pieces; }
  const std::vector<EhFramePiece> &getPieces() const { return Pieces; }

  std::vector<EhFrameCIE *> &getCIEs() { return CIEs; }
  const std::vector<EhFrameCIE *> &getCIEs() const { return CIEs; }

  size_t getSize() const override;

  void setOffset(uint32_t Offset) override;

  eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                           const LinkerConfig &Config) override;

  void dump(llvm::raw_ostream &OS) override;

private:
  std::vector<EhFramePiece> Pieces;
  std::vector<EhFrameCIE *> CIEs;
};

class FDEPiece {
public:
  FDEPiece(EhFramePiece &Piece, const EhFrameFragment &Source)
      : FDE(Piece), Source(Source) {}

  size_t getSize() const { return FDE.getSize(); }

  llvm::ArrayRef<uint8_t> getContent() const;

  eld::Expected<void> emit(MemoryRegion &Mr);

  EhFramePiece &getFDE() { return FDE; }
  const EhFramePiece &getFDE() const { return FDE; }

private:
  EhFramePiece &FDE;
  // The canonical CIE may come from a different input fragment.
  const EhFrameFragment &Source;
};

} // namespace eld

#endif
