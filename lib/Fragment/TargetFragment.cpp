//===- TargetFragment.cpp--------------------------------------------------===//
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

//===- TargetFragment.cpp -------------------------------------------------===//
//===----------------------------------------------------------------------===//

#include "eld/Fragment/TargetFragment.h"
#include "eld/Core/Module.h"
#include "eld/SymbolResolver/ResolveInfo.h"

using namespace eld;

TargetFragment::TargetFragment(Kind FragmentKind, ELFSection *Section,
                               ResolveInfo *Info, uint32_t Align, uint32_t Size)
    : Fragment(Fragment::Target, Section, Align), SymInfo(Info),
      TargetKind(FragmentKind), FragmentSize(Size) {}

TargetFragment::~TargetFragment() = default;

void TargetFragment::setSymInfo(ResolveInfo *Info) { SymInfo = Info; }

size_t TargetFragment::getSize() const { return FragmentSize; }

eld::Expected<void> TargetFragment::emit(MemoryRegion &Mr, Module &M,
                                         const LinkerConfig &Config) {
  if (getContent().data())
    memcpy(Mr.begin() + getOffset(Config.getDiagEngine()), getContent().data(),
           getSize());
  return {};
}

const std::string TargetFragment::getName() const {
  if (const ResolveInfo *Info = getSymInfo())
    return std::string(Info->getNameData());
  return {};
}
