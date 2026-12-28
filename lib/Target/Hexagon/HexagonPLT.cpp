//===- HexagonPLT.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "HexagonPLT.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/Memory.h"

using namespace eld;

// PLT0
HexagonPLT0 *HexagonPLT0::Create(eld::IRBuilder &I, HexagonGOT *G,
                                 ELFSection *O, ResolveInfo *R) {
  HexagonPLT0 *P = make<HexagonPLT0>(G, I, O, R, 4, sizeof(hexagon_plt0));
  O->addFragmentAndUpdateSize(P);

  // Create a relocation and point to the GOT.
  Relocation *HighReloc = nullptr;
  Relocation *LowReloc = nullptr;

  std::string SymbolName = "__gotplt0__";
  // create LDSymbol for the stub
  LDSymbol *PLTSymbol = I.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      O->getInputFile(), SymbolName, ResolveInfo::NoType, ResolveInfo::Define,
      ResolveInfo::Local,
      4, // size
      0, // value
      make<FragmentRef>(*G, 0), ResolveInfo::Internal,
      true /* isPostLTOPhase */);
  PLTSymbol->setShouldIgnore(false);

  HighReloc = Relocation::Create(llvm::ELF::R_HEX_B32_PCREL_X, 32,
                                 make<FragmentRef>(*P, 0), 0);
  HighReloc->setSymInfo(PLTSymbol->getResolveInfo());
  LowReloc = Relocation::Create(llvm::ELF::R_HEX_6_PCREL_X, 32,
                                make<FragmentRef>(*P, 4), 4);
  LowReloc->setSymInfo(PLTSymbol->getResolveInfo());
  O->addRelocation(HighReloc);
  O->addRelocation(LowReloc);

  return P;
}

// PLTN
HexagonPLTN *HexagonPLTN::Create(eld::IRBuilder &I, HexagonGOT *G,
                                 ELFSection *O, ResolveInfo *R) {
  HexagonPLTN *P = make<HexagonPLTN>(G, I, O, R, 4, sizeof(hexagon_plt1));
  O->addFragmentAndUpdateSize(P);

  // Create a relocation and point to the GOT.
  Relocation *HighReloc = nullptr;
  Relocation *LowReloc = nullptr;
  std::string SymbolName = "__gotpltn_for_" + std::string(R->getNameData());
  // create LDSymbol for the stub
  LDSymbol *PLTSymbol = I.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
      O->getInputFile(), SymbolName, ResolveInfo::NoType, ResolveInfo::Define,
      ResolveInfo::Local,
      4, // size
      0, // value
      make<FragmentRef>(*G, 0), ResolveInfo::Internal,
      true /* isPostLTOPhase */);
  PLTSymbol->setShouldIgnore(false);
  HighReloc = Relocation::Create(llvm::ELF::R_HEX_B32_PCREL_X, 32,
                                 make<FragmentRef>(*P, 0), 0);
  HighReloc->setSymInfo(PLTSymbol->getResolveInfo());
  LowReloc = Relocation::Create(llvm::ELF::R_HEX_6_PCREL_X, 32,
                                make<FragmentRef>(*P, 4), 4);
  LowReloc->setSymInfo(PLTSymbol->getResolveInfo());
  O->addRelocation(HighReloc);
  O->addRelocation(LowReloc);
  return P;
}
