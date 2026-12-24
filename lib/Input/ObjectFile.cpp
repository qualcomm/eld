//===- ObjectFile.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Input/ObjectFile.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Casting.h"
#include <cstdint>
#include <utility>

using namespace eld;

void ObjectFile::addSection(Section *S) { Sections.push_back(S); }

LDSymbol *ObjectFile::getLocalSymbol(unsigned int PIdx) const {
  if (PIdx >= LocalSymbols.size())
    return nullptr;
  return LocalSymbols[PIdx];
}

LDSymbol *ObjectFile::getSymbol(unsigned int PIdx) const {
  if (PIdx >= SymTab.size())
    return nullptr;
  return SymTab[PIdx];
}

LDSymbol *ObjectFile::getSymbol(std::string PName) const {
  for (auto *Sym : SymTab) {
    if (Sym->getNameData() == PName)
      return Sym;
  }
  return nullptr;
}

LDSymbol *ObjectFile::getLocalSymbol(llvm::StringRef PName) const {
  for (auto *Lsym : LocalSymbols) {
    if (Lsym->getNameData() == PName)
      return Lsym;
  }
  return nullptr;
}

void ObjectFile::addSymbol(LDSymbol *S) {
  SymTab.push_back(S);
  const ResolveInfo *Info = S->getResolveInfo();
  if (!Info)
    return;
  if (!Info->isLocal() || Info->isSection())
    return;
  LocalSymbolInfoMap[std::make_pair(S->getSectionIndex(), S->getValue())] = S;
}

bool ObjectFile::classof(const InputFile *E) {
  return E->isObjectFile() || E->isBitcode() || E->isDynamicLibrary() ||
         E->isInternal() || E->isExecutableELFFile() || E->isBinaryFile();
}

std::string ObjectFile::getFeaturesStr() const {
  return llvm::join(Features.begin(), Features.end(), ",");
}

const ResolveInfo *ObjectFile::getMatchingLocalSymbol(uint64_t SectionIndex,
                                                      uint64_t Value) const {
  std::pair<uint64_t, uint64_t> Entry = std::make_pair(SectionIndex, Value);
  if (LocalSymbolInfoMap.find(Entry) == LocalSymbolInfoMap.end())
    return nullptr;
  LDSymbol *Sym = LocalSymbolInfoMap.at(Entry);
  if (!Sym)
    return nullptr;
  return Sym->getResolveInfo();
}

void ObjectFile::addDependentSection(const ELFSection *A, ELFSection *B) {
  DependentSectionsMap[A].push_back(B);
}

const llvm::SmallVectorImpl<ELFSection *> &
ObjectFile::getDependentSections(const ELFSection *S) const {
  if (DependentSectionsMap.contains(S))
    return DependentSectionsMap.at(S);
  static auto Empty = llvm::SmallVector<ELFSection *, 0>();
  return Empty;
}
