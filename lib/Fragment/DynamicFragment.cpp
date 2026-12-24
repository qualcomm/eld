//===- DynamicFragment.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Fragment/DynamicFragment.h"
#include "eld/Core/Module.h"
#include "eld/Target/ELFDynamic.h"

using namespace eld;

DynamicFragment::DynamicFragment(ELFSection *S, ELFDynamic &Dynamic,
                                 uint32_t Align)
    : Fragment(Fragment::Type::Dynamic, S, Align), m_Dynamic(Dynamic) {}

size_t DynamicFragment::size() const { return m_Dynamic.numOfBytes(); }

eld::Expected<void> DynamicFragment::emit(MemoryRegion &Mr, Module &M,
                                          const LinkerConfig &Config) {
  // Apply dynamic entries based on final link state before emitting
  ELFSection *DynStr = M.getBackend().getDynStrSection();
  m_Dynamic.applyEntries(M.getBackend(), DynStr, M);

  uint8_t *Base = Mr.begin() + getOffset(Config.getDiagEngine());
  MemoryRegion SubRegion(Base, m_Dynamic.numOfBytes());
  m_Dynamic.emit(*getOwningSection(), SubRegion);
  return {};
}
