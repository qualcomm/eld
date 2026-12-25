//===- ELFSegment.h--------------------------------------------------------===//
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
#ifndef ELD_TARGET_ELFSEGMENT_H
#define ELD_TARGET_ELFSEGMENT_H
#include "eld/Config/Config.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/Object/RuleContainer.h"
#include "eld/Object/SectionMap.h"
#include "eld/Script/Expression.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {

class ELFSection;
struct PhdrSpec;

/** \class ELFSegment
 *  \brief decribe the program header for ELF executable or shared object
 */
class ELFSegment {
public:
  typedef std::vector<OutputSectionEntry *> SectionList;
  typedef SectionList::iterator iterator;
  typedef SectionList::const_iterator const_iterator;
  typedef SectionList::reverse_iterator reverse_iterator;
  typedef SectionList::const_reverse_iterator const_reverse_iterator;

  explicit ELFSegment(uint32_t Type, uint32_t Flags = llvm::ELF::PF_R,
                      Expression *Address = nullptr,
                      const PhdrSpec *Spec = nullptr);

public:
  ~ELFSegment() {}

  ///  -----  iterators  -----  ///
  iterator begin() { return OutputSections.begin(); }
  const_iterator begin() const { return OutputSections.begin(); }
  iterator end() { return OutputSections.end(); }
  const_iterator end() const { return OutputSections.end(); }

  reverse_iterator rbegin() { return OutputSections.rbegin(); }
  const_reverse_iterator rbegin() const { return OutputSections.rbegin(); }
  reverse_iterator rend() { return OutputSections.rend(); }
  const_reverse_iterator rend() const { return OutputSections.rend(); }

  ELFSection *front() { return OutputSections.front()->getSection(); }
  const ELFSection *front() const {
    return OutputSections.front()->getSection();
  }
  ELFSection *back() { return OutputSections.back()->getSection(); }
  const ELFSection *back() const { return OutputSections.back()->getSection(); }

  ///  -----  observers  -----  ///
  uint32_t getType() const { return Type; }
  uint64_t getOffset() const { return Offset; }
  uint64_t getVaddr() const { return Vaddr; }
  uint64_t getPaddr() const { return Paddr; }
  uint64_t getFilesz() const { return Filesz; }
  uint64_t getMemsz() const { return Memsz; }
  uint32_t getFlag() const { return Flag; }
  uint64_t getAlign() const { return Align; }

  // If the linker script requires this segment to have a fixed LMA address,
  // this function returns true.
  bool hasFixedLMA() const { return (FixedLMA != nullptr); }

  // Return the expression of the fixed segment address specified.
  Expression *getFixedLMA() const { return FixedLMA; }

  // Set the fixed LMA to the expression specified by the user.
  void setFixedLMA(Expression *Address) { FixedLMA = Address; }

  size_t size() const { return OutputSections.size(); }
  bool empty() const { return OutputSections.empty(); }
  void clear() { OutputSections.clear(); }

  bool isLoadSegment() const;

  ///  -----  modifiers  -----  ///
  void setOffset(uint64_t Offset) { this->Offset = Offset; }

  void setVaddr(uint64_t Vaddr) { this->Vaddr = Vaddr; }

  void setPaddr(uint64_t Paddr) { this->Paddr = Paddr; }

  void setFilesz(uint64_t Filesz) { this->Filesz = Filesz; }

  void setMemsz(uint64_t Memsz) { this->Memsz = Memsz; }

  void setFlag(uint32_t Flags) { Flag = Flags; }

  void setName(std::string Name) { this->Name = Name; }

  std::string getName() const { return Name; }

  void updateFlag(uint32_t Flags) {
    // PT_TLS segment should be PF_R
    if (llvm::ELF::PT_TLS != Type)
      Flag |= Flags;
  }

  void updateFlagPhdr(uint32_t Flags) { Flag |= Flags; }

  SectionList &getSections() { return OutputSections; }

  const SectionList &getSections() const { return OutputSections; }

  void setAlign(uint64_t Align) { this->Align = Align; }

  void setOrdinal(uint16_t Ordinal) { this->Ordinal = Ordinal; }

  uint16_t getOrdinal() { return Ordinal; }

  uint64_t getMaxSectionAlign() const { return MaxSectionAlign; }

  iterator insert(iterator position, OutputSectionEntry *outputSection);

  void append(OutputSectionEntry *outputSection);

  void sortSections();

  const PhdrSpec *getSpec() const { return Spec; }

  // -----------------------Segment Helper functions ----------------------
  static llvm::StringRef TypeToELFTypeStr(uint32_t);

  static std::string PermissionToELFPermissionsStr(uint32_t);

  // ---------------------NONE Segment support ----------------------------
  bool isNoneSegment() const { return llvm::StringRef(Name).lower() == "none"; }

private:
  std::string Name;      // Name of the segment
  uint32_t Type;         // Type of segment
  uint32_t Flag;         // Segment flags
  uint64_t Offset = 0x0; // File offset where segment is located, in bytes
  uint64_t Vaddr = 0x0;  // Virtual address of the segment
  uint64_t Paddr = 0x0;  // Physical address of the segment (OS-specific)
  uint64_t Filesz = 0x0; // # of bytes in file image of segment (may be 0)
  uint64_t Memsz = 0x0;  // # of bytes in mem image of segment (may be 0)
  uint64_t Align = 0x0;  // alignment constraint
  uint64_t MaxSectionAlign =
      0x0; // max alignment of the sections in this segment
  uint16_t Ordinal = 0x0;
  Expression *FixedLMA = nullptr;
  const PhdrSpec *Spec;
  SectionList OutputSections;
};

} // namespace eld

#endif
