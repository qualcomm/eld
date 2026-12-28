//===- EhFrameHdrSection.h-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_READERS_EHFRAMEHDRSECTION_H
#define ELD_READERS_EHFRAMEHDRSECTION_H

#include "eld/Fragment/EhFrameHdrFragment.h"
#include "eld/Readers/ELFSection.h"

namespace eld {

class DiagnosticEngine;
class ELFSection;
class EhFrameFragment;
class EhFrameHdrFragment;

class EhFrameHdrSection : public ELFSection {
public:
  EhFrameHdrSection(std::string Name, uint32_t Type, uint32_t Flags,
                    uint32_t EntrySize, uint64_t Size);

  static bool classof(const Section *S) {
    return S->getSectionKind() == Section::Kind::EhFrameHdr;
  }

  void addEhFrame(EhFrameFragment &Frame);

  size_t getNumCIE() const { return CIECount; }

  size_t getNumFDE() const { return FDECount; }

  size_t sizeOfHeader() const { return 12; }

  const std::vector<EhFrameFragment *> &getEhFrames() const { return EhFrames; }

private:
  std::vector<EhFrameFragment *> EhFrames;
  size_t CIECount = 0;
  size_t FDECount = 0;
};
} // namespace eld

#endif
