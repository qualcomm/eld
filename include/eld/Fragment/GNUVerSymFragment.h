//===- GNUVerSymFragment.h ------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===-------------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===-------------------------------------------------------------------------===//

#ifndef ELD_FRAGMENT_GNUVERSYMFRAGMENT_H
#define ELD_FRAGMENT_GNUVERSYMFRAGMENT_H

#include "eld/Fragment/Fragment.h"
#include "llvm/ADT/StringRef.h"
#include <vector>

namespace eld {
class ELFSEction;

/// .gnu.version(SHT_GNU_versym) section is an array of version IDs.
/// i'th entry of this array stores the version ID of the i'th symbol
/// in the dynamic symbol table. This array is of the same size as
/// the dynamic symbol table.
class GNUVerSymFragment : public Fragment {
public:
  GNUVerSymFragment(ELFSection *S, const std::vector<ResolveInfo *> &DynSyms,
                    uint32_t Align = 1);

  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Type::GNUVerSym;
  }

  eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                           const LinkerConfig &Config) override;

  size_t getSize() const override;

protected:
  const std::vector<ResolveInfo *> &DynamicSymbols;
};

} // namespace eld

#endif
