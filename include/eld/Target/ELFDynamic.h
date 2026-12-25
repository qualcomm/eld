//===- ELFDynamic.h--------------------------------------------------------===//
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
#ifndef ELD_TARGET_ELFDYNAMIC_H
#define ELD_TARGET_ELFDYNAMIC_H

#include "eld/Support/MemoryRegion.h"
#include "llvm/BinaryFormat/ELF.h"
#include <string>
#include <vector>

namespace eld {

class DynStrFragment;
class ELFSection;
class GNULDBackend;
class LinkerConfig;
class Module;

/** \class ELFDynamic
 *  \brief ELFDynamic is the .dynamic section in ELF shared and executable
 *  files.
 */
class ELFDynamic {
public:
  struct DynEntry {
    uint64_t tag = 0;
    uint64_t value = 0;
  };

  typedef std::vector<DynEntry> EntryListType;
  typedef EntryListType::iterator iterator;
  typedef EntryListType::const_iterator const_iterator;

public:
  ELFDynamic(LinkerConfig &Config, ELFSection &DynamicSection);

  virtual ~ELFDynamic() = default;

  size_t size() const;

  size_t getEntrySize() const;

  size_t getNumBytes() const;

  /// reserveEntries - reserve entries
  void reserveEntries(GNULDBackend &Backend, DynStrFragment *DynStr,
                      Module &LinkModule);

  /// reserveNeedEntry - reserve one DT_NEEDED/DT_RUNPATH entry.
  DynEntry *reserveNeedEntry();

  /// applyEntries - apply entries
  void applyEntries(GNULDBackend &Backend, const ELFSection *DynStrSect,
                    const Module &LinkModule);

  void applySoname(uint64_t StringTableIndex);

  const_iterator needBegin() const { return NeededEntries.begin(); }
  iterator needBegin() { return NeededEntries.begin(); }

  const_iterator needEnd() const { return NeededEntries.end(); }
  iterator needEnd() { return NeededEntries.end(); }

  /// emit
  void emit(const ELFSection &Section, MemoryRegion &Region) const;

  static std::string TagToString(uint64_t Tag);

  void reserveOne(uint64_t Tag);

  void applyOne(uint64_t Tag, uint64_t Value);

  size_t getSymbolSize() const;
  size_t relSize() const;
  size_t relaSize() const;

  LinkerConfig &getConfig() const { return LinkConfig; }

private:
  bool is32Bits() const;

  EntryListType DynamicEntries;
  EntryListType NeededEntries;
  // Counter for applyOne: entries are applied in reservation order, one-by-one.
  size_t NextEntryIndex = 0;

  LinkerConfig &LinkConfig;
  ELFSection &DynamicSection;
};

} // namespace eld

#endif
