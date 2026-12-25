//===- FillFragment.h------------------------------------------------------===//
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
#ifndef ELD_FRAGMENT_FILLFRAGMENT_H
#define ELD_FRAGMENT_FILLFRAGMENT_H

#include "eld/Fragment/Fragment.h"

namespace eld {

class ELFSection;
class LinkerConfig;

class FillFragment : public Fragment {
public:
  FillFragment(Module &Mod, uint64_t FillValue, size_t ByteCount,
               ELFSection *Section = nullptr, size_t Align = 1);

  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Fillment;
  }

  static bool classof(const FillFragment *) { return true; }

  size_t size() const override;

  virtual eld::Expected<void> emit(MemoryRegion &Mr, Module &Mod,
                                   const LinkerConfig &Config) override;

private:
  /// FillSize - The number of bytes to insert.
  size_t FillSize;
};

} // namespace eld

#endif
