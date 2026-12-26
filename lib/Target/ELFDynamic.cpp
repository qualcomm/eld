//===- ELFDynamic.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//
#include "eld/Target/ELFDynamic.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Fragment/DynStrFragment.h"
#include "eld/Fragment/GOT.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/Object/RuleContainer.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELF.h"
#include "llvm/Support/ErrorHandling.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Fragment/GNUVerNeedFragment.h"
#endif

using namespace eld;

//===----------------------------------------------------------------------===//
// ELFDynamic
//===----------------------------------------------------------------------===//
ELFDynamic::ELFDynamic(LinkerConfig &pConfig, ELFSection &pDynSection)
    : m_Config(pConfig), m_DynamicSection(pDynSection) {
  if (!m_Config.targets().is32Bits() && !m_Config.targets().is64Bits()) {
    m_Config.raise(Diag::unsupported_bitclass)
        << m_Config.targets().triple().str() << m_Config.targets().bitclass();
  }
  // Seed one entry so the section has non-zero size and survives
  // placeOutputSections. reserveEntries() clears this before the real entries
  // are reserved.
  reserveOne(llvm::ELF::DT_NULL);
}

bool ELFDynamic::is32Bits() const { return m_Config.targets().is32Bits(); }

size_t ELFDynamic::size() const {
  return (m_NeedList.size() + m_EntryList.size());
}

size_t ELFDynamic::numOfBytes() const { return size() * entrySize(); }

size_t ELFDynamic::entrySize() const {
  return is32Bits() ? sizeof(llvm::ELF::Elf32_Dyn)
                    : sizeof(llvm::ELF::Elf64_Dyn);
}

size_t ELFDynamic::symbolSize() const {
  return is32Bits() ? sizeof(llvm::ELF::Elf32_Sym)
                    : sizeof(llvm::ELF::Elf64_Sym);
}

size_t ELFDynamic::relSize() const {
  return is32Bits() ? sizeof(llvm::ELF::Elf32_Rel)
                    : sizeof(llvm::ELF::Elf64_Rel);
}

size_t ELFDynamic::relaSize() const {
  return is32Bits() ? sizeof(llvm::ELF::Elf32_Rela)
                    : sizeof(llvm::ELF::Elf64_Rela);
}

std::string ELFDynamic::TagToString(uint64_t Tag) {
#define INTOTAGSTR(ns, T)                                                      \
  if (Tag == ns::T)                                                            \
    return #T;

  INTOTAGSTR(llvm::ELF, DT_SONAME);
  INTOTAGSTR(llvm::ELF, DT_SYMBOLIC);
  INTOTAGSTR(llvm::ELF, DT_INIT);
  INTOTAGSTR(llvm::ELF, DT_FINI);
  INTOTAGSTR(llvm::ELF, DT_PREINIT_ARRAY);
  INTOTAGSTR(llvm::ELF, DT_PREINIT_ARRAYSZ);
  INTOTAGSTR(llvm::ELF, DT_INIT_ARRAY);
  INTOTAGSTR(llvm::ELF, DT_INIT_ARRAYSZ);
  INTOTAGSTR(llvm::ELF, DT_FINI_ARRAY);
  INTOTAGSTR(llvm::ELF, DT_HASH);
  INTOTAGSTR(llvm::ELF, DT_GNU_HASH);
  INTOTAGSTR(llvm::ELF, DT_SYMTAB);
  INTOTAGSTR(llvm::ELF, DT_SYMENT);
  INTOTAGSTR(llvm::ELF, DT_STRTAB);
  INTOTAGSTR(llvm::ELF, DT_STRSZ);
  INTOTAGSTR(llvm::ELF, DT_PLTGOT);
  INTOTAGSTR(llvm::ELF, DT_PLTREL);
  INTOTAGSTR(llvm::ELF, DT_JMPREL);
  INTOTAGSTR(llvm::ELF, DT_PLTRELSZ);
  INTOTAGSTR(llvm::ELF, DT_REL);
  INTOTAGSTR(llvm::ELF, DT_RELSZ);
  INTOTAGSTR(llvm::ELF, DT_RELENT);
  INTOTAGSTR(llvm::ELF, DT_RELA);
  INTOTAGSTR(llvm::ELF, DT_RELASZ);
  INTOTAGSTR(llvm::ELF, DT_RELAENT);
  INTOTAGSTR(llvm::ELF, DT_BIND_NOW);
  INTOTAGSTR(llvm::ELF, DT_FLAGS);
  INTOTAGSTR(llvm::ELF, DT_TEXTREL);
  INTOTAGSTR(llvm::ELF, DT_FLAGS_1);
  INTOTAGSTR(llvm::ELF, DT_DEBUG);
  INTOTAGSTR(llvm::ELF, DT_NULL);
  return "";
}

void ELFDynamic::reserveOne(uint64_t pTag) {
  m_EntryList.push_back({pTag, 0});
  m_DynamicSection.setSize(numOfBytes());
}

void ELFDynamic::applyOne(uint64_t pTag, uint64_t pValue) {
  assert(m_Idx < m_EntryList.size());
  m_EntryList[m_Idx].tag = pTag;
  m_EntryList[m_Idx].value = pValue;
  ++m_Idx;
}

std::optional<uint64_t>
ELFDynamic::getRelativeCountTag(const GNULDBackend &pBackend) const {
  const ELFSection *RelDyn = pBackend.getRelaDyn();
  if (!RelDyn)
    return std::nullopt;

  if (!llvm::object::getELFRelativeRelocationType(pBackend.getInfo().machine()))
    return std::nullopt;

  return RelDyn->isRela() ? llvm::ELF::DT_RELACOUNT : llvm::ELF::DT_RELCOUNT;
}

/// reserveEntries - reserve entries
void ELFDynamic::reserveEntries(GNULDBackend &pBackend, DynStrFragment *DynStr,
                                Module &pModule) {
  // Clear entries from any prior reservation (e.g. the seed in the
  // constructor).
  m_EntryList.clear();
  m_Idx = 0;
  if (LinkerConfig::DynObj == m_Config.codeGenType()) {
    // DT_SONAME is the 0th entry in the dynamic section.
    if (DynStr && !m_Config.options().soname().empty()) {
      reserveOne(llvm::ELF::DT_SONAME); // DT_SONAME
      applySoname(DynStr->addString(m_Config.options().soname()));
    }

    if (m_Config.options().bsymbolic())
      reserveOne(llvm::ELF::DT_SYMBOLIC); // DT_SYMBOLIC
  }

  if (pModule.getSection(".init") || m_Config.options().dtinit().size())
    reserveOne(llvm::ELF::DT_INIT); // DT_INIT

  if (pModule.getSection(".fini") || m_Config.options().dtfini().size())
    reserveOne(llvm::ELF::DT_FINI); // DT_FINI

  if (pModule.getSection(".preinit_array")) {
    reserveOne(llvm::ELF::DT_PREINIT_ARRAY);   // DT_PREINIT_ARRAY
    reserveOne(llvm::ELF::DT_PREINIT_ARRAYSZ); // DT_PREINIT_ARRAYSZ
  }

  if (pModule.getSection(".init_array")) {
    reserveOne(llvm::ELF::DT_INIT_ARRAY);   // DT_INIT_ARRAY
    reserveOne(llvm::ELF::DT_INIT_ARRAYSZ); // DT_INIT_ARRAYSZ
  }

  if (pModule.getSection(".fini_array")) {
    reserveOne(llvm::ELF::DT_FINI_ARRAY);   // DT_FINI_ARRAY
    reserveOne(llvm::ELF::DT_FINI_ARRAYSZ); // DT_FINI_ARRAYSZ
  }

  if (pModule.getSection(".hash"))
    reserveOne(llvm::ELF::DT_HASH); // DT_HASH

  if (pModule.getSection(".gnu.hash"))
    reserveOne(llvm::ELF::DT_GNU_HASH);

  if (pBackend.getDynSymSection()) {
    reserveOne(llvm::ELF::DT_SYMTAB); // DT_SYMTAB
    reserveOne(llvm::ELF::DT_SYMENT); // DT_SYMENT
  }

  if (DynStr) {
    reserveOne(llvm::ELF::DT_STRTAB); // DT_STRTAB
    reserveOne(llvm::ELF::DT_STRSZ);  // DT_STRSZ
  }

  if (pBackend.getGOTPLT() && pBackend.getGOTPLT()->size() != 0) {
    assert(pBackend.getGOTPLT()->hasVMA());
    reserveOne(llvm::ELF::DT_PLTGOT);
  }

  pBackend.reserveTargetDynamicEntries();

  if (std::optional<uint64_t> Tag = getRelativeCountTag(pBackend))
    reserveOne(*Tag);

  if (pModule.getSection(".rel.plt") || pModule.getSection(".rela.plt")) {
    reserveOne(llvm::ELF::DT_PLTREL);   // DT_PLTREL
    reserveOne(llvm::ELF::DT_JMPREL);   // DT_JMPREL
    reserveOne(llvm::ELF::DT_PLTRELSZ); // DT_PLTRELSZ
  }

  if (pModule.getSection(".rel.dyn")) {
    reserveOne(llvm::ELF::DT_REL);    // DT_REL
    reserveOne(llvm::ELF::DT_RELSZ);  // DT_RELSZ
    reserveOne(llvm::ELF::DT_RELENT); // DT_RELENT
  }

  if (pModule.getSection(".rela.dyn")) {
    reserveOne(llvm::ELF::DT_RELA);    // DT_RELA
    reserveOne(llvm::ELF::DT_RELASZ);  // DT_RELASZ
    reserveOne(llvm::ELF::DT_RELAENT); // DT_RELAENT
  }

  if (m_Config.options().hasNow() && !m_Config.options().hasNewDTags())
    reserveOne(llvm::ELF::DT_BIND_NOW);

  const bool ShouldEmitTextRel =
      pBackend.hasTextRel() || m_Config.options().textRelocsAllowed();

  // All values for new flags go here.
  uint64_t dt_flags = 0x0;
  if (m_Config.options().hasNow())
    dt_flags |= llvm::ELF::DF_BIND_NOW;
  if (m_Config.options().bsymbolic())
    dt_flags |= llvm::ELF::DF_SYMBOLIC;
  if (ShouldEmitTextRel)
    dt_flags |= llvm::ELF::DF_TEXTREL;
  if (pBackend.hasStaticTLS() &&
      (LinkerConfig::DynObj == m_Config.codeGenType()))
    dt_flags |= llvm::ELF::DF_STATIC_TLS;

  if ((m_Config.options().hasNewDTags() && dt_flags != 0x0) ||
      (dt_flags & llvm::ELF::DF_STATIC_TLS) != 0x0)
    reserveOne(llvm::ELF::DT_FLAGS);

  if (ShouldEmitTextRel)
    reserveOne(llvm::ELF::DT_TEXTREL);

  if (m_Config.options().hasNow() || m_Config.options().hasNoDelete() ||
      m_Config.options().hasGlobal() || m_Config.options().isPIE())
    reserveOne(llvm::ELF::DT_FLAGS_1);

  if (ShouldEmitTextRel)
    reserveOne(llvm::ELF::DT_TEXTREL); // DT_TEXTREL

  // Reserve versioning dynamic tags only when symbol versioning is enabled.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (auto verSym = pBackend.getGNUVerSymSection()) {
    if (verSym->size())
      reserveOne(llvm::ELF::DT_VERSYM);
  }

  if (auto verDef = pBackend.getGNUVerDefSection()) {
    if (verDef->size()) {
      reserveOne(llvm::ELF::DT_VERDEF);
      reserveOne(llvm::ELF::DT_VERDEFNUM);
    }
  }

  if (auto verNeed = pBackend.getGNUVerNeedSection()) {
    if (verNeed->size()) {
      reserveOne(llvm::ELF::DT_VERNEED);
      reserveOne(llvm::ELF::DT_VERNEEDNUM);
    }
  }
#endif

  reserveOne(llvm::ELF::DT_DEBUG); // for Debugging
  reserveOne(llvm::ELF::DT_NULL);  // for DT_NULL

  if (DynStr)
    pBackend.getDynStrSection()->setSize(DynStr->size());
}

/// Find the reserved GOTPLT0 slot in an output section
static const GOT *findGOTPLT0(OutputSectionEntry *Out) {
  if (!Out)
    return nullptr;
  for (RuleContainer *Rule : *Out)
    if (ELFSection *RS = Rule->getSection())
      for (Fragment *F : RS->getFragmentList())
        if (auto *G = llvm::dyn_cast<GOT>(F); G && G->getType() == GOT::GOTPLT0)
          return G;
  return nullptr;
}

/// applyEntries - apply entries
void ELFDynamic::applyEntries(GNULDBackend &pBackend,
                              const ELFSection *DynStrSect,
                              const Module &pModule) {
  if (LinkerConfig::DynObj == m_Config.codeGenType() &&
      m_Config.options().bsymbolic()) {
    applyOne(llvm::ELF::DT_SYMBOLIC, 0x0); // DT_SYMBOLIC
  }

  if (pModule.getSection(".init") && !m_Config.options().dtinit().size())
    applyOne(llvm::ELF::DT_INIT,
             pModule.getSection(".init")->addr()); // DT_INIT
  else if (m_Config.options().dtinit().size()) {
    const LDSymbol *symbol =
        pModule.getNamePool().findSymbol(m_Config.options().dtinit());
    assert(nullptr != symbol);
    applyOne(llvm::ELF::DT_INIT, symbol->value());
  }

  if (pModule.getSection(".fini") && !m_Config.options().dtfini().size())
    applyOne(llvm::ELF::DT_FINI,
             pModule.getSection(".fini")->addr()); // DT_FINI
  else if (m_Config.options().dtfini().size()) {
    const LDSymbol *symbol =
        pModule.getNamePool().findSymbol(m_Config.options().dtfini());
    assert(nullptr != symbol);
    applyOne(llvm::ELF::DT_FINI, symbol->value()); // DT_FINI
  }

  if (pModule.getSection(".preinit_array")) {
    // DT_PREINIT_ARRAY
    applyOne(llvm::ELF::DT_PREINIT_ARRAY,
             pModule.getSection(".preinit_array")->addr());
    // DT_PREINIT_ARRAYSZ
    applyOne(llvm::ELF::DT_PREINIT_ARRAYSZ,
             pModule.getSection(".preinit_array")->size());
  }

  if (pModule.getSection(".init_array")) {
    // DT_INIT_ARRAY
    applyOne(llvm::ELF::DT_INIT_ARRAY,
             pModule.getSection(".init_array")->addr());
    // DT_INIT_ARRAYSZ
    applyOne(llvm::ELF::DT_INIT_ARRAYSZ,
             pModule.getSection(".init_array")->size());
  }

  if (pModule.getSection(".fini_array")) {
    // DT_FINI_ARRAY
    applyOne(llvm::ELF::DT_FINI_ARRAY,
             pModule.getSection(".fini_array")->addr());
    // DT_FINI_ARRAYSZ
    applyOne(llvm::ELF::DT_FINI_ARRAYSZ,
             pModule.getSection(".fini_array")->size());
  }

  if (pModule.getSection(".hash"))
    applyOne(llvm::ELF::DT_HASH,
             pModule.getSection(".hash")->addr()); // DT_HASH

  if (pModule.getSection(".gnu.hash"))
    applyOne(llvm::ELF::DT_GNU_HASH, pModule.getSection(".gnu.hash")->addr());

  if (const ELFSection *DynSymSect = pBackend.getDynSymSection()) {
    ELFSection *DynSymOut = DynSymSect->getOutputELFSection();
    uint64_t DynSymAddr = DynSymOut ? (DynSymOut->addr() + DynSymSect->offset())
                                    : DynSymSect->addr();
    applyOne(llvm::ELF::DT_SYMTAB, DynSymAddr);   // DT_SYMTAB
    applyOne(llvm::ELF::DT_SYMENT, symbolSize()); // DT_SYMENT
  }

  if (DynStrSect) {
    ELFSection *DynStrOut = DynStrSect->getOutputELFSection();
    uint64_t DynStrAddr = DynStrOut ? (DynStrOut->addr() + DynStrSect->offset())
                                    : DynStrSect->addr();
    uint64_t DynStrSize = DynStrSect->size();
    applyOne(llvm::ELF::DT_STRTAB, DynStrAddr); // DT_STRTAB
    applyOne(llvm::ELF::DT_STRSZ, DynStrSize);  // DT_STRSZ
  }

  if (ELFSection *GOTPLT = pBackend.getGOTPLT())
    if (GOTPLT->size() != 0) {
      // DT_PLTGOT points at the reserved GOTPLT0 slot. The section's own
      // fragment list is empty after merge and its addr field is stale, so find
      // the slot by walking the output section.
      uint64_t PLTGOTAddr = GOTPLT->addr();
      if (const GOT *G = findGOTPLT0(GOTPLT->getOutputSection()))
        PLTGOTAddr = G->getAddr(m_Config.getDiagEngine());
      applyOne(llvm::ELF::DT_PLTGOT, PLTGOTAddr);
    }

  pBackend.applyTargetDynamicEntries();

  if (std::optional<uint64_t> Tag = getRelativeCountTag(pBackend)) {
    // DT_REL[A]COUNT counts the relative relocations that
    // GNULDBackend::sortRelocation keeps at the front of .rel[a].dyn, so both
    // must use the same predicate.
    uint64_t RelativeCount = 0;
    for (const Relocation *R : pBackend.getRelaDyn()->getRelocations())
      if (pBackend.isRelativeReloc(R))
        ++RelativeCount;
    applyOne(*Tag, RelativeCount);
  }

  if (pModule.getSection(".rel.plt")) {
    applyOne(llvm::ELF::DT_PLTREL, llvm::ELF::DT_REL); // DT_PLTREL
    applyOne(llvm::ELF::DT_JMPREL,
             pModule.getSection(".rel.plt")->addr()); // DT_JMPREL
    applyOne(llvm::ELF::DT_PLTRELSZ,
             pModule.getSection(".rel.plt")->size()); // DT_PLTRELSZ
  } else if (pModule.getSection(".rela.plt")) {
    applyOne(llvm::ELF::DT_PLTREL, llvm::ELF::DT_RELA); // DT_PLTREL
    applyOne(llvm::ELF::DT_JMPREL,
             pModule.getSection(".rela.plt")->addr()); // DT_JMPREL
    applyOne(llvm::ELF::DT_PLTRELSZ,
             pModule.getSection(".rela.plt")->size()); // DT_PLTRELSZ
  }

  if (pModule.getSection(".rel.dyn")) {
    applyOne(llvm::ELF::DT_REL,
             pModule.getSection(".rel.dyn")->addr()); // DT_REL
    applyOne(llvm::ELF::DT_RELSZ,
             pModule.getSection(".rel.dyn")->size()); // DT_RELSZ
    applyOne(llvm::ELF::DT_RELENT, relSize());        // DT_RELENT
  }

  if (pModule.getSection(".rela.dyn")) {
    applyOne(llvm::ELF::DT_RELA,
             pModule.getSection(".rela.dyn")->addr()); // DT_RELA
    applyOne(llvm::ELF::DT_RELASZ,
             pModule.getSection(".rela.dyn")->size()); // DT_RELASZ
    applyOne(llvm::ELF::DT_RELAENT, relaSize());       // DT_RELAENT
  }

  const bool ShouldEmitTextRel =
      pBackend.hasTextRel() || m_Config.options().textRelocsAllowed();

  if (ShouldEmitTextRel) {
    applyOne(llvm::ELF::DT_TEXTREL, 0x0); // DT_TEXTREL

    if (m_Config.options().warnSharedTextrel() &&
        LinkerConfig::DynObj == m_Config.codeGenType())
      m_Config.raise(Diag::warn_shared_textrel);
  }

  if (m_Config.options().hasNow() && !m_Config.options().hasNewDTags())
    applyOne(llvm::ELF::DT_BIND_NOW, 1);

  // All values for new flags go here.
  uint64_t dt_flags = 0x0;
  if (m_Config.options().bsymbolic())
    dt_flags |= llvm::ELF::DF_SYMBOLIC;
  if (m_Config.options().hasNow())
    dt_flags |= llvm::ELF::DF_BIND_NOW;
  if (ShouldEmitTextRel)
    dt_flags |= llvm::ELF::DF_TEXTREL;
  if (pBackend.hasStaticTLS() &&
      (LinkerConfig::DynObj == m_Config.codeGenType()))
    dt_flags |= llvm::ELF::DF_STATIC_TLS;

  if ((m_Config.options().hasNewDTags() && dt_flags != 0x0) ||
      (dt_flags & llvm::ELF::DF_STATIC_TLS) != 0)
    applyOne(llvm::ELF::DT_FLAGS, dt_flags);

  uint64_t dt_flags_1 = 0x0;
  if (m_Config.options().isPIE())
    dt_flags_1 |= llvm::ELF::DF_1_PIE;
  if (m_Config.options().hasNow())
    dt_flags_1 |= llvm::ELF::DF_1_NOW;
  if (LinkerConfig::DynObj == m_Config.codeGenType()) {
    if (m_Config.options().hasNoDelete())
      dt_flags_1 |= llvm::ELF::DF_1_NODELETE;
  }
  if (m_Config.options().hasGlobal())
    dt_flags_1 |= llvm::ELF::DF_1_GLOBAL;
  if (dt_flags_1 != 0x0)
    applyOne(llvm::ELF::DT_FLAGS_1, dt_flags_1);

  // Apply versioning dynamic tags only when symbol versioning is enabled.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (ELFSection *S = pBackend.getGNUVerSymSection()) {
    if (S->size())
      applyOne(llvm::ELF::DT_VERSYM, S->addr());
  }

  if (ELFSection *S = pBackend.getGNUVerDefSection()) {
    if (S->size()) {
      applyOne(llvm::ELF::DT_VERDEF, S->addr());
      // Def count equals section sh_info
      applyOne(llvm::ELF::DT_VERDEFNUM, S->getInfo());
    }
  }

  if (ELFSection *S = pBackend.getGNUVerNeedSection()) {
    if (S->size()) {
      applyOne(llvm::ELF::DT_VERNEED, S->addr());
      GNUVerNeedFragment *F = pBackend.getGNUVerNeedFragment();
      ASSERT(F, "Must not be null!");
      applyOne(llvm::ELF::DT_VERNEEDNUM, F->getNeedCount());
    }
  }
#endif

  applyOne(llvm::ELF::DT_DEBUG, 0x0); // for DT_DEBUG

  applyOne(llvm::ELF::DT_NULL, 0x0); // for DT_NULL
}

/// reserveNeedEntry - reserve one DT_NEEDED/DT_RUNPATH entry.
ELFDynamic::DynEntry *ELFDynamic::reserveNeedEntry() {
  m_NeedList.push_back({0, 0});
  return &m_NeedList.back();
}

/// emit
void ELFDynamic::emit(const ELFSection &pSection, MemoryRegion &pRegion) const {
  if (pRegion.size() < pSection.size()) {
    llvm::report_fatal_error(llvm::Twine("the given memory is smaller") +
                             llvm::Twine(" than the section's demand.\n"));
  }

  uint8_t *address = pRegion.begin();

  auto writeEntry = [&](const DynEntry &E) {
    if (is32Bits()) {
      llvm::ELF::Elf32_Dyn D;
      D.d_tag = static_cast<llvm::ELF::Elf32_Sword>(E.tag);
      D.d_un.d_val = static_cast<llvm::ELF::Elf32_Word>(E.value);
      memcpy(address, &D, sizeof(D));
      address += sizeof(D);
    } else {
      llvm::ELF::Elf64_Dyn D;
      D.d_tag = static_cast<llvm::ELF::Elf64_Sxword>(E.tag);
      D.d_un.d_val = static_cast<llvm::ELF::Elf64_Xword>(E.value);
      memcpy(address, &D, sizeof(D));
      address += sizeof(D);
    }
  };

  for (const DynEntry &E : m_NeedList)
    writeEntry(E);
  for (const DynEntry &E : m_EntryList)
    writeEntry(E);
}

void ELFDynamic::applySoname(uint64_t pStrTabIdx) {
  if (m_Config.getPrinter()->traceDynamicLinking())
    m_Config.raise(Diag::trace_set_soname) << m_Config.options().soname();
  applyOne(llvm::ELF::DT_SONAME, pStrTabIdx); // DT_SONAME
}
