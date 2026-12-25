//===- ELFSection.cpp------------------------------------------------------===//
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

#include "eld/Readers/ELFSection.h"
#include "eld/Object/OutputSectionEntry.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/BinaryFormat/ELF.h"
#include <sstream>

using namespace eld;

bool ELFSection::hasOffset() const { return (Offset != ~uint64_t(0)); }

bool ELFSection::hasSectionData() const { return (Fragments.size() > 0); }

bool ELFSection::isEligibleForICF() const {
  // Garbage collection marks dead sections as Ignore. Explicitly discarded
  // sections must not be candidates either.
  if (isIgnore() || isDiscard())
    return false;

  // Only allocated sections contribute code to the output image.
  if (!isAlloc())
    return false;

  // This initial pass folds only read-only executable PROGBITS sections.
  if (!isCode() || !isProgBits() || isWritable() || isTLS() || isMergeKind())
    return false;

  // Link-order and group sections have relationships that this pass does not
  // model.
  if (isLinkOrder() || isInGroup())
    return false;

  // Fixed-address sections must retain their original placement.
  if (isFixedAddr())
    return false;

  // Relocation-aware equivalence is not implemented yet.
  if (hasRelocData() || isFolded())
    return false;

  // These sections are streams/tables, not independent functions. This also
  // excludes legacy constructor/destructor tables with executable flags.
  llvm::StringRef SectionName(getName());
  if (SectionName == ".init" || SectionName == ".fini" ||
      SectionName.starts_with(".ctors") || SectionName.starts_with(".dtors") ||
      SectionName.starts_with(".init_array") ||
      SectionName.starts_with(".fini_array") ||
      SectionName.starts_with(".preinit_array"))
    return false;

  // A single fragment preserves every symbol's section-relative offset.
  return getFragmentCount() == 1 && getSize() != 0;
}

void ELFSection::addFragment(Fragment *F) {
  // Update Owning section.
  if (!F->getOwningSection())
    F->setOwningSection(this);
  // Update Alignment if necessary.
  if (AddrAlign < F->getAlignment())
    AddrAlign = F->getAlignment();
  /// Merge-string sections must consist of a single Fragment.
  if (isMergeStringKind())
    assert(Fragments.empty());
  Fragments.push_back(F);
}

void ELFSection::addFragmentAndUpdateSize(Fragment *F) {
  addFragment(F);
  SectionSize += F->getSize();
}

std::string ELFSection::getELFPermissionsStr(uint32_t permissions) {
#define INTOPERMISSIONSSTR(ns, enum)                                           \
  if (permissions & ns::enum) {                                                \
    if (!elfPermStr.empty())                                                   \
      elfPermStr += "|";                                                       \
    elfPermStr += #enum;                                                       \
  }

  std::string elfPermStr;
  INTOPERMISSIONSSTR(llvm::ELF, SHF_ALLOC);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_WRITE);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_LINK_ORDER);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_EXECINSTR);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_MERGE);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_STRINGS);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_GROUP);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_HEX_GPREL);
  INTOPERMISSIONSSTR(llvm::ELF, SHF_TLS);

  if (elfPermStr.empty())
    elfPermStr = "NONE";
  return elfPermStr;
}

std::string ELFSection::getSectionAnnotations() const {
  auto *ObjFile = llvm::dyn_cast_or_null<ELFObjectFile>(getInputFile());
  if (!ObjFile)
    return "";
  llvm::ArrayRef<std::string> Annotations = ObjFile->getSectionAnnotations(*this);
  std::ostringstream oss;
  for (size_t i = 0; i < Annotations.size(); ++i) {
    oss << Annotations[i];
    if (i != Annotations.size() - 1)
      oss << ", ";
  }
  return oss.str();
}

bool ELFSection::hasAnnotations() const {
  auto *ObjFile = llvm::dyn_cast_or_null<ELFObjectFile>(getInputFile());
  return ObjFile && ObjFile->hasSectionAnnotations(*this);
}

void ELFSection::addSectionAnnotation(const std::string &Annotation) {
  if (Annotation.empty())
    return;
  auto *ObjFile = llvm::dyn_cast_or_null<ELFObjectFile>(getInputFile());
  if (!ObjFile)
    return;
  ObjFile->addSectionAnnotation(*this, Annotation);
}
// If an input section is in the form of "foo.N" where N is a number,
// return N. Otherwise, returns 65536, which is one greater than the
// lowest priority.
int ELFSection::getPriority() const {
  llvm::StringRef S = getName();
  size_t Pos = S.rfind('.');
  if (Pos == llvm::StringRef::npos)
    return 65536;
  int V;
  if (S.substr(Pos + 1).getAsInteger(10, V))
    return 65536;
  return V;
}

Relocation *ELFSection::createOneReloc() {
  Relocation *R = Relocation::Create();
  addRelocation(R);
  return R;
}

Fragment *ELFSection::getFirstFragmentInRule() const {
  OutputSectionEntry *OE = getOutputSection();
  if (!OE || !OE->size())
    return nullptr;
  for (auto &In : *OE) {
    if (In->getSection()->getSize())
      return In->getSection()->getFrontFragment();
  }
  return nullptr;
}

uint64_t ELFSection::getPAddr() const {
  OutputSectionEntry *OE = getOutputSection();
  if (!OE)
    return 0;
  return OE->getPAddr();
}

void ELFSection::setPaddr(uint64_t A) {
  OutputSectionEntry *OE = getOutputSection();
  ASSERT(OE, "expected output section");
  OE->setPaddr(A);
}

void ELFSection::setOffsetAndAddr(uint64_t SectionOffset) {
  setOffset(SectionOffset);
  const OutputSectionEntry *OutputEntry = getOutputSection();
  if (!OutputEntry)
    return;
  Addr = SectionOffset + OutputEntry->getSection()->getAddr();
}

std::string ELFSection::getDecoratedName(const GeneralOptions &options) const {
  std::string decoratedName = SectionName;
  if (!options.shouldShowRMSectNameInDiag())
    return decoratedName;
  std::optional<std::string> RMSectName;
  RMSectName = getRMSectName();
  if (RMSectName)
    decoratedName += "(" + RMSectName.value() + ")";
  return decoratedName;
}

std::optional<std::string> ELFSection::getRMSectName() const {
  std::optional<std::string> RMSectName;
  if (const ObjectFile *objFile =
          llvm::dyn_cast_or_null<const ObjectFile>(getInputFile())) {
    RMSectName = objFile->getRuleMatchingSectName(getIndex());
  }
  return RMSectName;
}

std::string ELFSection::getLocation(uint64_t Offset,
                                    const GeneralOptions &Options) const {
  std::string SectionName = getDecoratedName(Options);
  std::string SectionAndOffset = SectionName;
  if (Offset) {
    SectionAndOffset += "+0x";
    SectionAndOffset += llvm::Twine::utohexstr(Offset).str();
  }
  SectionAndOffset.push_back(')');

  if (InputFile *F = getOriginalInput()) {
    if (auto *I = F->getInput())
      return I->decoratedPath() + ":(" + SectionAndOffset;
  }
  return std::string(getName()) + ":(" + SectionAndOffset;
}
