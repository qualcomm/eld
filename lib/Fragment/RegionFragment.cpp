//===- RegionFragment.cpp--------------------------------------------------===//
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

//===- RegionFragment.cpp -------------------------------------------------===//
//===----------------------------------------------------------------------===//

#include "eld/Fragment/RegionFragment.h"
#include "eld/Core/Module.h"
#include "llvm/Support/Endian.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// RegionFragment
//===----------------------------------------------------------------------===//
RegionFragment::RegionFragment(llvm::StringRef Region, ELFSection *Section,
                               Fragment::Type RegionKind, uint32_t Align)
    : Fragment(RegionKind, Section, Align), FragmentRegion(Region) {}

RegionFragment::~RegionFragment() = default;

size_t RegionFragment::getSize() const {
  if (isNull())
    return 0;
  return getRegion().size();
}

eld::Expected<void> RegionFragment::emit(MemoryRegion &Region,
                                         Module &LinkModule,
                                         const LinkerConfig &Config) {
  if (!getSize())
    return {};

  uint8_t *Out = Region.begin() + getOffset(Config.getDiagEngine());
  memcpy(Out, getRegion().data(), getSize());
  // Fill with padding value as requested by the user.
  if (this->getPaddingSize() == 0)
    return {};
  Out = Region.begin() + getOffset(Config.getDiagEngine()) - getPaddingSize();
  std::optional<uint64_t> OptPaddingValue =
      LinkModule.getFragmentPaddingValue(this);
  if (!OptPaddingValue)
    return {};
  uint64_t PaddingValue = *OptPaddingValue;
  uint32_t ValueSize = Fragment::getPaddingValueSize(PaddingValue);
  if (PaddingValue == 0)
    return {};
  uint64_t FillPaddingSize = this->getPaddingSize();
  // pattern fillment
  size_t NumTiles = FillPaddingSize / ValueSize;
  for (size_t I = 0; I != NumTiles; ++I) {
    switch (ValueSize) {
    case 1:
      llvm::support::endian::write<uint8_t, llvm::endianness::big>(
          Out + I * ValueSize, PaddingValue);
      break;
    case 2:
      llvm::support::endian::write16be(Out + I * ValueSize, PaddingValue);
      break;
    case 4:
      llvm::support::endian::write32be(Out + I * ValueSize, PaddingValue);
      break;
    case 8:
      llvm::support::endian::write64be(Out + I * ValueSize, PaddingValue);
      break;
    }
  }
  return {};
}

void RegionFragment::copyData(void *Dest, uint32_t NumBytes,
                              uint64_t SourceOffset) const {
  std::memcpy(Dest, this->getRegion().begin() + SourceOffset, NumBytes);
}

template <typename T> bool RegionFragment::setContent(T Value) {
  if (getSize() < sizeof(T))
    return false;
  std::memcpy(const_cast<char *>(getRegion().data()), &Value, sizeof(T));
  return true;
}

template bool RegionFragment::setContent<uint32_t>(uint32_t);
template bool RegionFragment::setContent<uint64_t>(uint64_t);
