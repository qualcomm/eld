//===- DynamicFragment.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Fragment/DynamicFragment.h"
#include "eld/Core/Module.h"
#include "eld/Target/ELFDynamic.h"

using namespace eld;

DynamicFragment::DynamicFragment(ELFSection *Section, ELFDynamic &Dynamic,
                                 uint32_t Align)
    : Fragment(Fragment::Type::Dynamic, Section, Align), DynamicTable(Dynamic) {
}

size_t DynamicFragment::getSize() const { return getDynamic().getNumBytes(); }

eld::Expected<void> DynamicFragment::emit(MemoryRegion &Mr, Module &M,
                                          const LinkerConfig &Config) {
  // Apply dynamic entries based on final link state before emitting
  ELFSection *DynStr = M.getBackend().getDynStrSection();
  getDynamic().applyEntries(M.getBackend(), DynStr, M);

  uint8_t *Base = Mr.begin() + getOffset(Config.getDiagEngine());
  MemoryRegion SubRegion(Base, getDynamic().getNumBytes());
  getDynamic().emit(*getOwningSection(), SubRegion);
  return {};
}
