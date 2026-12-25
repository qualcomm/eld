//===- GNUVerSymFragment.cpp ----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===---------------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===---------------------------------------------------------------------------===//
#include "eld/Fragment/GNUVerSymFragment.h"
#include "eld/Core/Module.h"
#include "eld/Target/GNULDBackend.h"

using namespace eld;

GNUVerSymFragment::GNUVerSymFragment(ELFSection *S,
                                     const std::vector<ResolveInfo *> &DynSyms,
                                     uint32_t Align)
    : Fragment(Fragment::Type::GNUVerSym, S, Align), DynamicSymbols(DynSyms) {}

size_t GNUVerSymFragment::getSize() const { return DynamicSymbols.size() * 2; }

eld::Expected<void> GNUVerSymFragment::emit(MemoryRegion &MR, Module &M,
                                            const LinkerConfig &Config) {
  uint8_t *Buf = MR.begin() + getOffset(Config.getDiagEngine());
  GNULDBackend &Backend = M.getBackend();
  for (const auto *DynSym : DynamicSymbols) {
    auto optVerID = Backend.getSymbolVersionID(DynSym);
    ASSERT(optVerID.has_value(), "All dynamic symbols must have a version ID!");
    uint16_t VerNum = optVerID.value();
    *reinterpret_cast<uint16_t *>(Buf) = VerNum;
    Buf += 2;
  }
  return {};
}
