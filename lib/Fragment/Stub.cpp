//===- Stub.cpp------------------------------------------------------------===//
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

#include "eld/Fragment/Stub.h"
#include "eld/Core/Module.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/Memory.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/Support/Casting.h"
#include <sstream>
#include <string>

using namespace eld;

Stub::Stub() : Fragment(Fragment::Stub) {}

Stub::~Stub() = default;

void Stub::setSymInfo(ResolveInfo *Info) { StubSymbol = Info; }

void Stub::addFixup(DWord Offset, SWord Addend, Type RelocType) {
  assert(Offset < getSize());
  FixupList.push_back(make<Fixup>(Offset, Addend, RelocType));
}

void Stub::addFixup(const Fixup &ExistingFixup) {
  assert(ExistingFixup.getOffset() < getSize());
  FixupList.push_back(make<Fixup>(ExistingFixup));
}

size_t Stub::getSize() const { return ThisSize; }

eld::Expected<void> Stub::emit(MemoryRegion &Mr, Module &M,
                               const LinkerConfig &Config) {
  memcpy(Mr.begin() + getOffset(Config.getDiagEngine()), getContent(),
         getSize());
  return {};
}

std::string
Stub::getTargetSymbolContextForReloc(const Relocation &Reloc,
                                     uint32_t RelocAddend,
                                     bool UseOldStyleTrampolineName) const {
  const ResolveInfo *Info = Reloc.getSymInfo();
  if (UseOldStyleTrampolineName)
    return Info->getNameData();
  if (!Info->isLocal())
    return Info->getNameData();
  ObjectFile *Objfile =
      llvm::dyn_cast_or_null<ObjectFile>(Info->getResolvedOrigin());
  if (!Objfile)
    return Info->getNameData();
  ELFSection *OwningSection = Info->getOwningSection();
  if (!OwningSection)
    return Info->getNameData();
  const ResolveInfo *TargetLocalSymbol =
      Objfile->getMatchingLocalSymbol(OwningSection->getIndex(), RelocAddend);
  if (!TargetLocalSymbol)
    return Info->getNameData();
  return std::string(Info->getNameData()) + "#(" +
         TargetLocalSymbol->getNameData() + ")";
}

std::string Stub::getStubName(const Relocation &Reloc, bool IsClone,
                              bool IsSectionRelative, int64_t NumBranchIsland,
                              int64_t NumClone, uint32_t RelocAddend,
                              bool UseOldStyleTrampolineName) const {
  const ResolveInfo *Info = Reloc.getSymInfo();
  std::stringstream Ss;
  if (IsClone)
    Ss << "clone_" << NumClone << "_for_" << Info->getNameData();
  else if (Reloc.getTargetRef() && Reloc.getTargetRef()->getFragment())
    Ss << "trampoline_for_"
       << getTargetSymbolContextForReloc(Reloc, RelocAddend,
                                         UseOldStyleTrampolineName)
       << "_from_"
       << Reloc.getTargetRef()
              ->getFragment()
              ->getOwningSection()
              ->getName()
              .str()
       << "_"
       << Reloc.getTargetRef()
              ->getFragment()
              ->getOwningSection()
              ->getInputFile()
              ->getInput()
              ->getInputOrdinal();
  else
    Ss << "trampoline_" << NumBranchIsland << "_for_" << Info->getNameData();

  if (IsSectionRelative)
    Ss << "#"
       << "(" << RelocAddend << ")";
  return Ss.str();
}
