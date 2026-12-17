//===- GOT.cpp-------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Fragment/GOT.h"
#include "eld/Core/Module.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/ErrorHandling.h"

using namespace eld;

GOT::GOT(GOTType EntryType, ELFSection *Section, ResolveInfo *Info,
         uint32_t Align, uint32_t Size)
    : Fragment(Fragment::Got, Section, Align), EntrySymbol(Info),
      EntrySize(Size), GotType(EntryType) {}

GOT::~GOT() = default;

void GOT::setSymInfo(ResolveInfo *Info) { EntrySymbol = Info; }

size_t GOT::getSize() const { return EntrySize; }

eld::Expected<void> GOT::emit(MemoryRegion &Mr, Module &M,
                              const LinkerConfig &Config) {
  std::memcpy(Mr.begin() + getOffset(Config.getDiagEngine()),
              getContent(&M.getBackend()).data(), getSize());
  return {};
}

uint64_t GOT::getTPOffset(const GNULDBackend *Backend) {
  return Backend ? Backend->getTPToExecutableTLSBlockOffset().value_or(0) : 0;
}

const std::string GOT::getName() const {
  if (const ResolveInfo *Info = getSymInfo())
    return (llvm::Twine("GOT entry for ") + Info->getNameData()).str();
  return {};
}

llvm::StringRef GOT::getGOTTypeAsStr(GOTType EntryType) {
  switch (EntryType) {
  case GOTType::Regular:
    return "GOT";
  case GOTType::GOTPLT0:
    return "GOTPLT0";
  case GOTType::GOTPLTN:
    return "GOTPLT";
  case GOTType::TLS_DESC:
    return "TLS_DESC";
  case GOTType::TLS_GD:
    return "TLS_GD";
  case GOTType::TLS_LD:
    return "TLS_LD";
  case GOTType::TLS_IE:
    return "TLS_IE";
  case GOTType::TLS_LE:
    return "TLS_LE";
  }
  llvm_unreachable("Invalid GOTType!");
}
