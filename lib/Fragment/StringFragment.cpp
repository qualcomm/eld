//===- StringFragment.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Fragment/StringFragment.h"
#include "eld/Core/Module.h"
#include "llvm/Support/Endian.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// StringFragment
//===----------------------------------------------------------------------===//
StringFragment::StringFragment(std::string Text, ELFSection *Section)
    : Fragment(Fragment::String, Section), FragmentString(std::move(Text)) {}

StringFragment::~StringFragment() = default;

size_t StringFragment::getSize() const {
  if (isNull())
    return 0;
  // Include \0.
  return (FragmentString.size() + 1);
}

eld::Expected<void> StringFragment::emit(MemoryRegion &Region,
                                         Module &LinkModule,
                                         const LinkerConfig &Config) {
  uint8_t *Out = Region.begin() + getOffset(Config.getDiagEngine());
  memcpy(Out, FragmentString.c_str(), getSize());

  // Fill with padding value as requested by the user.
  if (this->getPaddingSize() == 0)
    return {};
  Out = Region.begin() + getOffset(Config.getDiagEngine()) - getPaddingSize();
  std::optional<uint64_t> RequestedPadding =
      LinkModule.getFragmentPaddingValue(this);
  if (!RequestedPadding)
    return {};
  uint64_t PaddingValue = *RequestedPadding;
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
