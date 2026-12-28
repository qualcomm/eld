//===- PLT.cpp-------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Fragment/PLT.h"
#include "eld/Core/Module.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/Twine.h"

using namespace eld;

PLT::PLT(PLTType Type, GOT *Got, ELFSection *Section, ResolveInfo *Info,
         uint32_t Align, uint32_t Size)
    : Fragment(Fragment::Plt, Section, Align), GotEntry(Got), EntrySymbol(Info),
      EntrySize(Size), EntryType(Type) {}

PLT::~PLT() = default;

void PLT::setSymInfo(ResolveInfo *Info) { EntrySymbol = Info; }

size_t PLT::getSize() const { return EntrySize; }

eld::Expected<void> PLT::emit(MemoryRegion &Mr, Module &M,
                              const LinkerConfig &Config) {
  memcpy(Mr.begin() + getOffset(Config.getDiagEngine()), getContent().data(),
         getSize());
  return {};
}

const std::string PLT::getName() const {
  if (const ResolveInfo *Info = getSymInfo())
    return (llvm::Twine("PLT entry for ") + Info->getNameData()).str();
  return {};
}
