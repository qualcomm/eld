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

GOT::GOT(GOTType T, ELFSection *O, ResolveInfo *R, uint32_t Align,
         uint32_t Size)
    : Fragment(Fragment::Got, O, Align), ThisSymInfo(R), ThisSize(Size),
      ThisValueType(Default), GotType(T) {}

GOT::~GOT() {}

void GOT::setSymInfo(ResolveInfo *PSymInfo) { ThisSymInfo = PSymInfo; }

size_t GOT::size() const { return ThisSize; }

eld::Expected<void> GOT::emit(MemoryRegion &Mr, Module &M) {
  std::memcpy(Mr.begin() + getOffset(M.getConfig().getDiagEngine()),
              getContent(&M.getBackend()).data(), size());
  return {};
}

uint64_t GOT::getTPOffset(const GNULDBackend *Backend) {
  return Backend ? Backend->getTPToExecutableTLSBlockOffset().value_or(0) : 0;
}

const std::string GOT::name() const {
  if (!ThisSymInfo)
    return "";
  return (llvm::Twine("GOT entry for ") + ThisSymInfo->name()).str();
}

llvm::StringRef GOT::getGOTTypeAsStr(GOTType T) {
  switch (T) {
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
