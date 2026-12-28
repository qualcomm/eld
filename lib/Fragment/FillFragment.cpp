//===- FillFragment.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//

#include "eld/Fragment/FillFragment.h"
#include "eld/Core/Module.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// FillFragment
//===----------------------------------------------------------------------===//
FillFragment::FillFragment(Module &LinkModule, uint64_t FillValue,
                           size_t ByteCount, ELFSection *Section, size_t Align)
    : Fragment(Fragment::Fillment, Section, Align), FillByteCount(ByteCount) {
  LinkModule.setFragmentPaddingValue(this, FillValue);
}

size_t FillFragment::getSize() const { return FillByteCount; }

eld::Expected<void> FillFragment::emit(MemoryRegion &Region, Module &LinkModule,
                                       const LinkerConfig &Config) {
  uint8_t *Out = Region.begin() + getOffset(Config.getDiagEngine());
  uint64_t PaddingValue = *LinkModule.getFragmentPaddingValue(this);
  uint32_t ValueSize = Fragment::getPaddingValueSize(PaddingValue);
  if (!ValueSize)
    return {};
  if (ValueSize == 1) {
    memset(Out, PaddingValue, getSize());
    return {};
  }

  // pattern fillment
  size_t NumTiles = getSize() / ValueSize;
  size_t Remainder = getSize() % ValueSize;
  for (size_t I = 0; I != NumTiles; ++I)
    memcpy(Out + I * ValueSize, &PaddingValue, ValueSize);

  if (Remainder > 0)
    memcpy(Out + NumTiles * ValueSize, &PaddingValue, Remainder);
  return {};
}
