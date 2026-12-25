//===- ELFSegment.cpp------------------------------------------------------===//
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
#include "eld/Target/ELFSegment.h"
#include "eld/Config/Config.h"
#include "eld/Readers/ELFSection.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ELFSegment
//===----------------------------------------------------------------------===//
ELFSegment::ELFSegment(uint32_t Type, uint32_t Flags, Expression *Address,
                       const PhdrSpec *Spec)
    : Type(Type), Flag(Flags), Spec(Spec) {
  if (Address)
    setFixedLMA(Address);
}

bool ELFSegment::isLoadSegment() const {
  return getType() == llvm::ELF::PT_LOAD;
}

ELFSegment::iterator ELFSegment::insert(ELFSegment::iterator position,
                                        OutputSectionEntry *outputSection) {
  return OutputSections.insert(position, outputSection);
}

void ELFSegment::append(OutputSectionEntry *outputSection) {
  ELFSection *section = outputSection->getSection();
  assert(nullptr != section);
  if (section->getAddrAlign() > MaxSectionAlign)
    MaxSectionAlign = section->getAddrAlign();
  OutputSections.push_back(outputSection);
  if (isLoadSegment())
    outputSection->setLoadSegment(this);
}

void ELFSegment::sortSections() {
  std::stable_sort(OutputSections.begin(), OutputSections.end(),
                   [](OutputSectionEntry *a, OutputSectionEntry *b) {
                     return a->getSection()->getAddr() <
                            b->getSection()->getAddr();
                   });
}

llvm::StringRef ELFSegment::TypeToELFTypeStr(uint32_t type) {
#define INTOELFTSTR(ns, enum)                                                  \
  case ns::enum:                                                               \
    return #enum;

  switch (type) {
    INTOELFTSTR(llvm::ELF, PT_NULL);
    INTOELFTSTR(llvm::ELF, PT_LOAD);
    INTOELFTSTR(llvm::ELF, PT_DYNAMIC);
    INTOELFTSTR(llvm::ELF, PT_INTERP);
    INTOELFTSTR(llvm::ELF, PT_NOTE);
    INTOELFTSTR(llvm::ELF, PT_SHLIB);
    INTOELFTSTR(llvm::ELF, PT_PHDR);
    INTOELFTSTR(llvm::ELF, PT_ARM_EXIDX);
    INTOELFTSTR(llvm::ELF, PT_GNU_EH_FRAME);
    INTOELFTSTR(llvm::ELF, PT_TLS);
    INTOELFTSTR(llvm::ELF, PT_GNU_STACK);
  default:
    break;
  }
  return "Not Defined";
}

std::string ELFSegment::PermissionToELFPermissionsStr(uint32_t permissions) {
#define INTOPERMISSIONSSTR(ns, enum)                                           \
  if (permissions & ns::enum) {                                                \
    if (!elfPermStr.empty())                                                   \
      elfPermStr += "|";                                                       \
    elfPermStr += #enum;                                                       \
  }
  std::string elfPermStr;
  INTOPERMISSIONSSTR(llvm::ELF, PF_R);
  INTOPERMISSIONSSTR(llvm::ELF, PF_W);
  INTOPERMISSIONSSTR(llvm::ELF, PF_X);
  INTOPERMISSIONSSTR(llvm::ELF, PF_MASKOS);
  INTOPERMISSIONSSTR(llvm::ELF, PF_MASKPROC);
  return elfPermStr;
}
