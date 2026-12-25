//===- ScriptMemoryRegion.h------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_OBJECT_SCRIPTMEMORYREGION_H
#define ELD_OBJECT_SCRIPTMEMORYREGION_H

#include "eld/PluginAPI/Expected.h"
#include "eld/Script/MemoryDesc.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

namespace eld {

class ELFSection;
class OutputSectionEntry;
class MemoryDesc;

class ScriptMemoryRegion {
public:
  enum MemoryAttributes {
    NoAttributes = 0,
    Write = 0x1,
    Alloc = 0x2,
    Execute = 0x4,
    Progbits = 0x8
  };
  explicit ScriptMemoryRegion(MemoryDesc *RegionDesc);

  void addOutputSectionVMA(const OutputSectionEntry *OutputSection);

  void addOutputSectionLMA(const OutputSectionEntry *OutputSection);

  void verifyMemoryUsage(LinkerConfig &Config);

  eld::Expected<uint64_t> getOrigin() const;

  eld::Expected<uint64_t> getLength() const;

  // This is to support ALIGN_WITH_INPUT. For ALIGN_WITH_INPUT
  // the physical address is computed based on the physical address
  // of the previous section, and adding the virtual address offset
  // of the current section
  const OutputSectionEntry *getPreviousOutputSection() const {
    if (OutputSections.empty())
      return nullptr;
    return OutputSections.back();
  }

  // We used to have only one function called getAddr and there
  // was no way to differentiate between a call to virtual address
  // or physical address. Now we need this separate to support
  // ALIGN_WITH_INPUT
  uint64_t getVirtualAddr();

  uint64_t getPhysicalAddr(OutputSectionEntry *OutputSection);

  void dumpMap(llvm::raw_ostream &OS);

  void dumpMemoryUsage(llvm::raw_ostream &OS);

  const MemoryDesc *getMemoryDesc() const { return RegionDesc; }

  void clearMemoryRegion() {
    OutputSections.clear();
    Cursor.reset();
    OverflowDiagnostics.clear();
    FirstOverflowingSection = nullptr;
  }

  bool checkCompatibilityAndAssignMemorySpecToOutputSection(
      OutputSectionEntry *OutputSection);

  eld::Expected<void> parseMemoryAttributes();

  // --print-memory-usage
  eld::Expected<void> printMemoryUsage(llvm::raw_ostream &OS) const;

  // Print the header for dumping memory usage information
  static void printHeaderForMemoryUsage(llvm::raw_ostream &OS);

  // Retrieve the name of the memory region
  std::string getName() const;

  // Retrieve the name of the memory region along with quotes if they were
  // present in the linker scripts.
  std::string getDecoratedName() const;

  // Check if the output section contains a VMA address specified by the
  // user for any override. If the VMA is within the memory region it will
  // be included, if not it will not be part of the image layout but not
  // counted against the memory region
  bool containsVMA(uint64_t Addr) const;

private:
  size_t getSize() const;

  bool isCompatible(const ELFSection *Section) const;

  void addOutputSection(const OutputSectionEntry *OutputSection);

private:
  MemoryDesc *RegionDesc;
  llvm::SmallVector<const OutputSectionEntry *, 4> OutputSections;
  uint32_t AttrFlags = 0;
  uint32_t AttrNegFlags = 0;
  uint32_t AttrInvertedFlags = 0;
  uint32_t AttrInvertedNegFlags = 0;
  std::optional<uint64_t> Cursor;
  const OutputSectionEntry *FirstOverflowingSection = nullptr;
  std::vector<std::unique_ptr<plugin::DiagnosticEntry>> OverflowDiagnostics;
};

} // end namespace eld

#endif
