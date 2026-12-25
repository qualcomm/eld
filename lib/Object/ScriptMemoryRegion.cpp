//===- ScriptMemoryRegion.cpp----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Object/ScriptMemoryRegion.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/Script/Expression.h"
#include "eld/Support/Utils.h"
#include "llvm/Support/Format.h"

using namespace eld;

ScriptMemoryRegion::ScriptMemoryRegion(MemoryDesc *RegionDesc)
    : RegionDesc(RegionDesc) {}

void ScriptMemoryRegion::addOutputSectionVMA(
    const OutputSectionEntry *OutputSection) {
  Cursor = OutputSection->getSection()->getAddr();
  addOutputSection(OutputSection);
}

void ScriptMemoryRegion::addOutputSectionLMA(
    const OutputSectionEntry *OutputSection) {
  Cursor = OutputSection->getSection()->getPAddr();
  addOutputSection(OutputSection);
}

void ScriptMemoryRegion::addOutputSection(
    const OutputSectionEntry *OutputSection) {
  const ELFSection *Section = OutputSection->getSection();
  if (!Section->isTBSS())
    Cursor = Cursor.value() + Section->getSize();
  OutputSections.push_back(OutputSection);
  // Do not add duplicates when called for VMA and PMA when the memory region
  // is the same
  if (getSize() > getLength().value() &&
      FirstOverflowingSection != OutputSection) {
    OverflowDiagnostics.push_back(
        std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
            Diag::error_memory_region_exceeded_limit,
            {std::string(getName()), std::string(OutputSection->getName()),
             utility::toHex(getSize() - getLength().value())})));
    FirstOverflowingSection = OutputSection;
  }
}

void ScriptMemoryRegion::verifyMemoryUsage(LinkerConfig &Config) {
  auto ExpectedLength = getLength();
  if (ExpectedLength && !ExpectedLength.value() &&
      Config.showLinkerScriptWarnings()) {
    Expression *Length = getMemoryDesc()->getMemorySpec().getLength();
    Config.raise(Diag::warn_memory_region_has_zero_size)
        << Length->getContext() << getName();
  }
  if (FirstOverflowingSection) {
    for (auto &Overflow : OverflowDiagnostics)
      Config.raiseDiagEntry(std::move(Overflow));
    return;
  }
  if (!getSize() && Config.showLinkerScriptMemoryWarnings())
    Config.raise(Diag::warn_memory_region_zero_sized) << getName();
  Config.raise(Diag::verbose_verified_add_memory_region) << getName();
}

eld::Expected<uint64_t> ScriptMemoryRegion::getOrigin() const {
  Expression *Origin = getMemoryDesc()->getMemorySpec().getOrigin();
  return Origin->evaluateAndReturnError();
}

eld::Expected<uint64_t> ScriptMemoryRegion::getLength() const {
  Expression *Length = getMemoryDesc()->getMemorySpec().getLength();
  return Length->evaluateAndReturnError();
}

size_t ScriptMemoryRegion::getSize() const {
  if (OutputSections.empty())
    return 0;
  return Cursor.value() - getOrigin().value();
}

uint64_t ScriptMemoryRegion::getVirtualAddr() {
  if (!Cursor)
    Cursor = getOrigin().value();
  return Cursor.value();
}

uint64_t
ScriptMemoryRegion::getPhysicalAddr(OutputSectionEntry *OutputSection) {
  if (!Cursor) {
    Cursor = getOrigin().value();
    // Happens only for the first output section in the memory region
    if (OutputSection->getProlog().hasAlignWithInput())
      Cursor = Cursor.value() +
               (OutputSection->getSection()->getAddr() -
                OutputSection->getEpilog().getRegion().getOrigin().value());
  }
  const OutputSectionEntry *Previous = getPreviousOutputSection();
  // If the physical address requested for the output section lives in the same
  // memory region
  if (OutputSection->getProlog().hasAlignWithInput() && Previous) {
    bool SameVMARegion = Previous->getEpilog().getVMARegionName() ==
                         OutputSection->getEpilog().getVMARegionName();
    bool SameLMARegion = Previous->getEpilog().getLMARegionName() ==
                         OutputSection->getEpilog().getLMARegionName();
    if (SameVMARegion && SameLMARegion)
      Cursor = Previous->getSection()->getPAddr() +
               (OutputSection->getSection()->getAddr() -
                Previous->getSection()->getAddr());
  }
  return Cursor.value();
}

// This function parses the attributes used to match against section
// flags when placing output sections in a memory region. These flags
// are only used when an explicit memory region name is not used.
eld::Expected<void> ScriptMemoryRegion::parseMemoryAttributes() {
  std::string Attributes =
      getMemoryDesc()->getMemorySpec().getMemoryAttributes();
  // Nothing to do
  if (Attributes.empty())
    return eld::Expected<void>();
  bool FoundInvertedFlags = false;
  char Prev = 0;
  for (const auto &C : Attributes) {
    char Attr = tolower(C);
    switch (Attr) {
    case '(':
    case ')':
      break;
    case '!': {
      if (FoundInvertedFlags && Prev == '!')
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::error_inverted_allowed_only_once,
                                    {getName()}));
      std::swap(AttrFlags, AttrNegFlags);
      std::swap(AttrInvertedFlags, AttrInvertedNegFlags);
      FoundInvertedFlags = !FoundInvertedFlags;
      break;
    }
    case 'r':
      AttrInvertedFlags |= ScriptMemoryRegion::MemoryAttributes::Write;
      break;
    case 'w':
      AttrFlags |= ScriptMemoryRegion::MemoryAttributes::Write;
      break;
    case 'x':
      AttrFlags |= ScriptMemoryRegion::MemoryAttributes::Execute;
      break;
    case 'a':
      AttrFlags |= ScriptMemoryRegion::MemoryAttributes::Alloc;
      break;
    case 'i':
    case 'l':
      AttrFlags |= ScriptMemoryRegion::MemoryAttributes::Progbits;
      break;
    default:
      break;
    }
    Prev = C;
  }
  if (FoundInvertedFlags && (AttrFlags || AttrNegFlags)) {
    std::swap(AttrFlags, AttrNegFlags);
    std::swap(AttrInvertedFlags, AttrInvertedNegFlags);
  }
  if (FoundInvertedFlags && (!AttrInvertedFlags && !AttrNegFlags)) {
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::error_no_inverted_flags_present, {getName()}));
  }
  return eld::Expected<void>();
}

bool ScriptMemoryRegion::isCompatible(const ELFSection *Section) const {
  uint32_t SectionFlags = 0;
  if (Section->isAlloc())
    SectionFlags |= ScriptMemoryRegion::MemoryAttributes::Alloc;
  if (Section->isWritable())
    SectionFlags |= ScriptMemoryRegion::MemoryAttributes::Write;
  if (Section->isCode())
    SectionFlags |= ScriptMemoryRegion::MemoryAttributes::Execute;
  if (Section->isProgBits())
    SectionFlags |= ScriptMemoryRegion::MemoryAttributes::Progbits;
  if ((SectionFlags & AttrNegFlags) || (~SectionFlags & AttrInvertedNegFlags))
    return false;
  return (SectionFlags & AttrFlags) || (~SectionFlags & AttrInvertedFlags);
}

bool ScriptMemoryRegion::checkCompatibilityAndAssignMemorySpecToOutputSection(
    OutputSectionEntry *OutputSection) {
  // No need to override the region if the region is alrady there
  if (OutputSection->getEpilog().hasRegion())
    return true;
  ELFSection *Section = OutputSection->getSection();
  if (!Section->isAlloc())
    return true;
  if (!isCompatible(Section))
    return false;
  const StrToken *RegionToken =
      getMemoryDesc()->getMemorySpec().getMemoryDescriptorToken();
  OutputSection->getEpilog().setRegion(this, RegionToken);
  if (!OutputSection->getEpilog().hasLMARegion() &&
      !OutputSection->getProlog().hasLMA())
    OutputSection->getEpilog().setLMARegion(this, RegionToken);
  return true;
}

eld::Expected<void>
ScriptMemoryRegion::printMemoryUsage(llvm::raw_ostream &Os) const {
  auto PrintSize = [&](uint64_t Size) {
    if ((Size & 0x3fffffff) == 0)
      Os << llvm::format_decimal(Size >> 30, 10) << " GB";
    else if ((Size & 0xfffff) == 0)
      Os << llvm::format_decimal(Size >> 20, 10) << " MB";
    else if ((Size & 0x3ff) == 0)
      Os << llvm::format_decimal(Size >> 10, 10) << " KB";
    else
      Os << " " << llvm::format_decimal(Size, 10) << " B";
  };
  auto MemoryLength = getLength();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(MemoryLength);
  uint64_t Size = getSize();
  Os << llvm::right_justify(getName(), 16);
  Os << ": ";
  PrintSize(Size);
  uint64_t Length = MemoryLength.value();
  if (Length != 0) {
    PrintSize(Length);
    double Percent = Size * 100.0 / Length;
    Os << "    " << llvm::format("%6.2f%%", Percent);
  }
  Os << '\n';
  return eld::Expected<void>();
}

void ScriptMemoryRegion::printHeaderForMemoryUsage(llvm::raw_ostream &Os) {
  Os << "Memory region         Used Size  Region Size  %age Used\n";
}

std::string ScriptMemoryRegion::getName() const {
  return getMemoryDesc()->getMemorySpec().getMemoryDescriptor();
}

std::string ScriptMemoryRegion::getDecoratedName() const {
  return getMemoryDesc()->getMemorySpec().getDecoratedMemoryDescriptor();
}

bool ScriptMemoryRegion::containsVMA(uint64_t Addr) const {
  uint64_t Origin = getOrigin().value();
  uint64_t Length = getLength().value();
  return (Addr >= Origin) && (Addr <= Origin + Length);
}
