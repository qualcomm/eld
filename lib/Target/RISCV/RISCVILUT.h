//===- RISCVILUT.h--------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_RISCV_ILUT_H
#define ELD_TARGET_RISCV_ILUT_H

#include "eld/Fragment/TargetFragment.h"
#include "llvm/ADT/DenseMap.h"
#include <map>
#include <set>
#include <vector>

namespace eld {

class ELFSection;
class Fragment;
class RegionFragmentEx;
class Relocation;
class RISCVLDBackend;

// Materializes the Xqccmi instruction lookup table and records the source
// instruction ranges that can be replaced by qc.cm.ilut.
class RISCVILUTFragment final : public TargetFragment {
public:
  using RelocationIndex =
      llvm::DenseMap<const Fragment *,
                     std::map<uint64_t, std::vector<const Relocation *>>>;

  RISCVILUTFragment(RISCVLDBackend &B, ELFSection *O);

  size_t getSize() const override;
  eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                           const LinkerConfig &Config) override;
  void dump(llvm::raw_ostream &OS) override;

  void collectBranchTargets(ELFSection &Sec,
                            const RelocationIndex &Relocations);
  void scanCodeSections(const std::vector<ELFSection *> &Sections,
                        const RelocationIndex &Relocations);
  void finalizeContents();

  bool hasEntries() const { return !Entries.empty(); }
  unsigned getDEC() const { return DEC; }

  // Return the ILUT index and source size for a selected source range.
  bool getRelaxation(const Fragment *F, uint64_t Offset, unsigned &Index,
                     unsigned &SourceSize) const;

  // Rewrite all selected source ranges. Ranges are applied from high to low
  // offsets within each fragment because deletion shifts later references.
  bool applyRelaxations();

  // True when the fragment has at least one pending ILUT edit.
  static bool hasPendingILUTEdit(class RegionFragmentEx &Region);

  static bool fixupPCRelativeInstructions(class RegionFragmentEx &Region,
                                          uint32_t DeleteOffset,
                                          uint32_t DeleteSize,
                                          uint32_t PreservedPrefix);

  // Repair direct PC-relative branches after all deferred deletions for the
  // fragment have been selected, but before the buffer is compacted.
  static bool fixupPCRelativeInstructions(class RegionFragmentEx &Region);

private:
  struct Entry {
    std::vector<uint8_t> Bytes;
    unsigned Size = 0;
  };

  struct Use {
    const Fragment *F = nullptr;
    uint64_t Offset = 0;
    unsigned SourceSize = 0;
    unsigned EntryIndex = 0;
  };

  void writeTo(uint8_t *Buf);

  std::vector<Entry> Entries;
  std::map<std::pair<const Fragment *, uint64_t>, Use> Uses;
  std::map<const Fragment *, std::set<uint64_t>> BranchTargets;
  unsigned DEC = 0;
  size_t ThisSize = 0;
  bool Applied = false;
  RISCVLDBackend &Backend;
};

} // namespace eld

#endif // ELD_TARGET_RISCV_ILUT_H
