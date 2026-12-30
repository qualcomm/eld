//===- EhFrameHdrSection.cpp-----------------------------------------------===//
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


#include "eld/Readers/EhFrameHdrSection.h"
#include "eld/Fragment/EhFrameFragment.h"

using namespace eld;

EhFrameHdrSection::EhFrameHdrSection(std::string Name, uint32_t Type,
                                     uint32_t Flags, uint32_t EntrySize,
                                     uint64_t Size)
    : ELFSection(Section::Kind::EhFrameHdr, LinkerSectionKind::EhFrameHdr, Name,
                 Flags, EntrySize, /*AddrAlign=*/0, Type, /*Info=*/0,
                 /*Link=*/nullptr, Size, /*PAddr=*/0) {}

void EhFrameHdrSection::addEhFrame(EhFrameFragment &Frame) {
  EhFrames.push_back(&Frame);
}

size_t EhFrameHdrSection::getNumCIE() const {
  size_t Count = 0;
  for (const EhFrameFragment *Frame : EhFrames)
    Count += Frame->getCIEs().size();
  return Count;
}

size_t EhFrameHdrSection::getNumFDE() const {
  size_t Count = 0;
  for (const EhFrameFragment *Frame : EhFrames)
    for (const EhFrameCIE *CIE : Frame->getCIEs())
      Count += CIE->getNumFDE();
  return Count;
}
