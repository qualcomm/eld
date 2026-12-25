//===- ELFSegmentFactory.cpp-----------------------------------------------===//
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
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Object/SectionMap.h"
#include "eld/Target/ELFSegment.h"
#include <algorithm>

using namespace eld;

//===----------------------------------------------------------------------===//
// ELFSegmentFactory
//===----------------------------------------------------------------------===//

ELFSegment *ELFSegmentFactory::find(uint32_t Type) {
  for (auto &segment : SegmentList) {
    if (segment->getType() == Type)
      return segment;
  }
  return nullptr;
}

ELFSegment *ELFSegmentFactory::find(uint32_t Type, uint32_t RequiredFlags,
                                    uint32_t ExcludedFlags) {
  for (auto &segment : SegmentList) {
    if (segment->getType() == Type &&
        (segment->getFlag() & RequiredFlags) == RequiredFlags &&
        (segment->getFlag() & ExcludedFlags) == 0x0) {
      return segment;
    }
  }
  return nullptr;
}

std::vector<ELFSegment *> ELFSegmentFactory::getSegments(uint32_t Type) const {
  std::vector<ELFSegment *> ELFSegments;
  for (auto &segment : SegmentList) {
    if (segment->getType() == Type)
      ELFSegments.push_back(segment);
  }
  return ELFSegments;
}

ELFSegment *ELFSegmentFactory::findr(uint32_t Type, uint32_t RequiredFlags,
                                     uint32_t ExcludedFlags) {
  for (auto segment = SegmentList.rbegin(), segEnd = SegmentList.rend();
       segment != segEnd; ++segment) {
    ELFSegment *Seg = *segment;
    if (Seg->getType() == Type &&
        (Seg->getFlag() & RequiredFlags) == RequiredFlags &&
        (Seg->getFlag() & ExcludedFlags) == 0x0) {
      return Seg;
    }
  }
  return nullptr;
}

uint32_t ELFSegmentFactory::size() const { return SegmentList.size(); }

void ELFSegmentFactory::sortSegments() {
  std::stable_sort(SegmentList.begin(), SegmentList.end(),
                   [](ELFSegment *s1, ELFSegment *s2) {
                     uint64_t type1 = s1->getType();
                     uint64_t type2 = s2->getType();

                     if (type1 == type2)
                       return false;

                     // The single PT_PHDR segment is required to precede any
                     // loadable
                     // segment.  We simply make it always first.
                     if (type1 == llvm::ELF::PT_PHDR)
                       return true;
                     if (type2 == llvm::ELF::PT_PHDR)
                       return false;

                     // The single PT_INTERP segment is required to precede any
                     // loadable
                     // segment.  We simply make it always second.
                     if (type1 == llvm::ELF::PT_INTERP)
                       return true;
                     if (type2 == llvm::ELF::PT_INTERP)
                       return false;

                     // We then put PT_LOAD segments before any other segments.
                     if (type1 == llvm::ELF::PT_LOAD)
                       return true;
                     if (type2 == llvm::ELF::PT_LOAD)
                       return false;

                     // We put the PT_GNU_RELRO segment last, because that is
                     // where the
                     // dynamic linker expects to find it
                     if (type1 == llvm::ELF::PT_GNU_RELRO)
                       return false;
                     if (type2 == llvm::ELF::PT_GNU_RELRO)
                       return true;

                     // We put the PT_TLS segment last except for the
                     // PT_GNU_RELRO
                     // segment, because that is where the dynamic linker
                     // expects to
                     // find
                     if (type1 == llvm::ELF::PT_TLS)
                       return false;
                     if (type2 == llvm::ELF::PT_TLS)
                       return true;

                     // Otherwise compare the types to establish an arbitrary
                     // ordering.
                     // FIXME: Should figure out if we should just make all
                     // other types
                     // compare
                     // equal, but if so, we should probably do the same for
                     // atom flags
                     // and
                     // change
                     // users of this to use stable_sort.
                     return type1 < type2;
                   });
}
