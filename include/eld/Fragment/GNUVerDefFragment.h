//===- GNUVerDefFragment.h ------------------------------------------------===//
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
#ifndef ELD_FRAGMENT_GNUVERDEFFRAGMENT_H
#define ELD_FRAGMENT_GNUVERDEFFRAGMENT_H

#include "eld/Fragment/Fragment.h"
#include <cstdint>
#include <vector>

namespace eld {
class DiagnosticEngine;
class DynStrFragment;

/// .gnu.version_d(SHT_GNU_verdef) section contains the symbol version
/// definitions for the symbols that are defined by the module.
class GNUVerDefFragment : public Fragment {
public:
  GNUVerDefFragment(ELFSection *S, uint32_t Align = 1);

  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Type::GNUVerDef;
  }

  template <class ELFT>
  eld::Expected<void> computeVersionDefs(Module &M, const LinkerConfig &Config,
                                         DynStrFragment *DynStr,
                                         DiagnosticEngine &DE);

  eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                           const LinkerConfig &Config) override;

  size_t getSize() const override;

  template <class ELFT> eld::Expected<void> emitImpl(uint8_t *Buf, Module &M);

  size_t getDefCount() const { return VersionDefs.size(); }

public:
  struct VerDefInfo {
    uint16_t VersionID = 0;
    uint32_t VersionNameOffset = 0;
    uint32_t VersionNameHash = 0;
    std::vector<uint32_t> DependencyNameOffsets;
  };

protected:
  std::vector<VerDefInfo> VersionDefs;
  size_t VerDefEntrySize = 0;
  size_t VerdAuxEntrySize = 0;
};

} // namespace eld

#endif // ELD_FRAGMENT_GNUVERDEFFRAGMENT_H
