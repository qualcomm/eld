//===- RegionFragment.h----------------------------------------------------===//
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

#ifndef ELD_FRAGMENT_REGIONFRAGMENT_H
#define ELD_FRAGMENT_REGIONFRAGMENT_H

#include "eld/Fragment/Fragment.h"
#include "llvm/ADT/StringRef.h"

namespace eld {
class LinkerConfig;

/** \class RegionFragment
 *  \brief RegionFragment is a kind of Fragment containing input memory region
 */
// Region fragment expression
class RegionFragment : public Fragment {
public:
  RegionFragment(llvm::StringRef Region, ELFSection *Section,
                 Fragment::Type RegionKind, uint32_t Align = 1);

  ~RegionFragment() override;

  const llvm::StringRef getRegion() const { return FragmentRegion; }
  llvm::StringRef getRegion() { return FragmentRegion; }

  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Region;
  }

  void setRegion(llvm::StringRef Region) { FragmentRegion = Region; }

  static bool classof(const RegionFragment *) { return true; }

  template <typename T> bool setContent(T Value);

  size_t getSize() const override;

  eld::Expected<void> emit(MemoryRegion &Region, Module &LinkModule,
                           const LinkerConfig &Config) override;

  virtual void copyData(void *Dest, uint32_t NumBytes,
                        uint64_t SourceOffset) const;

protected:
  llvm::StringRef FragmentRegion;
};

} // namespace eld

#endif
