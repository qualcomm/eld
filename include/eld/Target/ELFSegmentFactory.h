//===- ELFSegmentFactory.h-------------------------------------------------===//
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
#ifndef ELD_TARGET_ELFSEGMENTFACTORY_H
#define ELD_TARGET_ELFSEGMENTFACTORY_H

#include "llvm/ADT/iterator_range.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/DataTypes.h"
#include <vector>

namespace eld {

class ELFSegment;

/** \class ELFSegmentFactory
 *  \brief provide the interface to create and delete an ELFSegment
 */
class ELFSegmentFactory {
public:
  typedef std::vector<ELFSegment *> Segments;
  using SegmentRange = llvm::iterator_range<Segments::iterator>;

  SegmentRange getSegmentRange() {
    return llvm::make_range(SegmentList.begin(), SegmentList.end());
  }

  const ELFSegment *front() const { return SegmentList.front(); }
  ELFSegment *front() { return SegmentList.front(); }
  const ELFSegment *back() const { return SegmentList.back(); }
  ELFSegment *back() { return SegmentList.back(); }

  void clear() { SegmentList.clear(); }

  bool empty() const { return SegmentList.empty(); }

  ELFSegment *find(uint32_t Type);

  std::vector<ELFSegment *> getSegments(uint32_t Type) const;

  ELFSegment *find(uint32_t Type, uint32_t RequiredFlags,
                   uint32_t ExcludedFlags);

  ELFSegment *findr(uint32_t Type, uint32_t RequiredFlags,
                    uint32_t ExcludedFlags);

  void push_back(ELFSegment *Segment) { SegmentList.push_back(Segment); }

  Segments &getSegments() { return SegmentList; }

  void addSegment(ELFSegment *E) { SegmentList.push_back(E); }

  const Segments &getSegments() const { return SegmentList; }

  void sortSegments();

  uint32_t size() const;

private:
  Segments SegmentList;
};

} // namespace eld

#endif
