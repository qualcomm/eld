//===- AArch64PLT.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "AArch64PLT.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/Memory.h"

using namespace eld;

// PLT0
AArch64PLT0 *AArch64PLT0::Create(eld::IRBuilder &I, AArch64GOT *G,
                                 ELFSection *O, ResolveInfo *R) {
  AArch64PLT0 *P = (make<AArch64PLT0>(G, I, O, R, 4, sizeof(aarch64_plt0)));

  std::string SymbolName = "__gotplt0__";
  // create LDSymbol for the stub
  LDSymbol *PLTSymbol = I.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      O->getInputFile(), SymbolName, ResolveInfo::NoType, ResolveInfo::Define,
      ResolveInfo::Local,
      4, // size
      0, // value
      make<FragmentRef>(*G, 0), ResolveInfo::Default,
      true /* isPostLTOPhase */);
  PLTSymbol->setShouldIgnore(false);
  Relocation *PageReloc = nullptr;
  Relocation *LoadReloc = nullptr;
  Relocation *AddReloc = nullptr;
  PageReloc = Relocation::Create(llvm::ELF::R_AARCH64_ADR_PREL_PG_HI21_NC, 32,
                                 make<FragmentRef>(*P, 0x4), 0x10);
  PageReloc->setSymInfo(PLTSymbol->getResolveInfo());
  LoadReloc = Relocation::Create(llvm::ELF::R_AARCH64_LDST64_ABS_LO12_NC, 32,
                                 make<FragmentRef>(*P, 0x8), 0x10);
  LoadReloc->setSymInfo(PLTSymbol->getResolveInfo());
  AddReloc = Relocation::Create(llvm::ELF::R_AARCH64_ADD_ABS_LO12_NC, 32,
                                make<FragmentRef>(*P, 0xc), 0x10);
  AddReloc->setSymInfo(PLTSymbol->getResolveInfo());
  O->addRelocation(PageReloc);
  O->addRelocation(LoadReloc);
  O->addRelocation(AddReloc);
  return P;
}

// PLTN
AArch64PLTN *AArch64PLTN::Create(eld::IRBuilder &I, AArch64GOT *G,
                                 ELFSection *O, ResolveInfo *R) {
  AArch64PLTN *P = (make<AArch64PLTN>(G, I, O, R, 4, sizeof(aarch64_plt1)));

  std::string SymbolName = "__gotpltn_for_" + std::string(R->getNameData());
  // create LDSymbol for the stub
  LDSymbol *PLTSymbol = I.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      O->getInputFile(), SymbolName, ResolveInfo::NoType, ResolveInfo::Define,
      ResolveInfo::Local,
      4, // size
      0, // value
      make<FragmentRef>(*G, 0), ResolveInfo::Default,
      true /* isPostLTOPhase */);
  PLTSymbol->setShouldIgnore(false);
  Relocation *PageReloc = nullptr;
  Relocation *LoadReloc = nullptr;
  Relocation *AddReloc = nullptr;
  PageReloc = Relocation::Create(llvm::ELF::R_AARCH64_ADR_PREL_PG_HI21_NC, 32,
                                 make<FragmentRef>(*P, 0), 0);
  PageReloc->setSymInfo(PLTSymbol->getResolveInfo());
  LoadReloc = Relocation::Create(llvm::ELF::R_AARCH64_LDST64_ABS_LO12_NC, 32,
                                 make<FragmentRef>(*P, 4), 0);
  LoadReloc->setSymInfo(PLTSymbol->getResolveInfo());
  AddReloc = Relocation::Create(llvm::ELF::R_AARCH64_ADD_ABS_LO12_NC, 32,
                                make<FragmentRef>(*P, 8), 0);
  AddReloc->setSymInfo(PLTSymbol->getResolveInfo());
  O->addRelocation(PageReloc);
  O->addRelocation(LoadReloc);
  O->addRelocation(AddReloc);

  return P;
}
