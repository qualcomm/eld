//===- ELFDynamic.cpp------------------------------------------------------===//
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
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/ErrorHandling.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Fragment/GNUVerNeedFragment.h"
#endif

using namespace eld;

//===----------------------------------------------------------------------===//
// ELFDynamic
//===----------------------------------------------------------------------===//
ELFDynamic::ELFDynamic(LinkerConfig &Config, ELFSection &DynamicSection)
    : LinkConfig(Config), DynamicSection(DynamicSection) {
  const auto &Options = getConfig().getTargetOptions();
  if (!Options.is32Bits() && !Options.is64Bits()) {
    getConfig().raise(Diag::unsupported_bitclass)
        << Options.getTriple().str() << Options.getBitClass();
  }
  // Seed one entry so the section has non-zero size and survives
  // placeOutputSections. reserveEntries() clears this before the real entries
  // are reserved.
  reserveOne(llvm::ELF::DT_NULL);
}

bool ELFDynamic::is32Bits() const {
  return getConfig().getTargetOptions().is32Bits();
}

size_t ELFDynamic::size() const {
  return (NeededEntries.size() + DynamicEntries.size());
}

size_t ELFDynamic::getNumBytes() const { return size() * getEntrySize(); }

size_t ELFDynamic::getEntrySize() const {
  return is32Bits() ? sizeof(llvm::ELF::Elf32_Dyn)
                    : sizeof(llvm::ELF::Elf64_Dyn);
}

size_t ELFDynamic::getSymbolSize() const {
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

void ELFDynamic::reserveOne(uint64_t Tag) {
  DynamicEntries.push_back({Tag, 0});
  DynamicSection.setSize(getNumBytes());
}

void ELFDynamic::applyOne(uint64_t Tag, uint64_t Value) {
  assert(NextEntryIndex < DynamicEntries.size());
  DynamicEntries[NextEntryIndex++] = {Tag, Value};
}

/// reserveEntries - reserve entries
void ELFDynamic::reserveEntries(GNULDBackend &Backend, DynStrFragment *DynStr,
                                Module &LinkModule) {
  // Clear entries from any prior reservation (e.g. the seed in the
  // constructor).
  DynamicEntries.clear();
  NextEntryIndex = 0;
  if (LinkConfig.isSharedLibraryOrPIE()) {
    // DT_SONAME is the 0th entry in the dynamic section.
    if (DynStr && !LinkConfig.getOptions().getSOName().empty()) {
      reserveOne(llvm::ELF::DT_SONAME); // DT_SONAME
      applySoname(DynStr->addString(LinkConfig.getOptions().getSOName()));
    }

    if (LinkConfig.getOptions().getBsymbolic())
      reserveOne(llvm::ELF::DT_SYMBOLIC); // DT_SYMBOLIC
  }

  if (LinkModule.getSection(".init") ||
      LinkConfig.getOptions().getDtInit().size())
    reserveOne(llvm::ELF::DT_INIT); // DT_INIT

  if (LinkModule.getSection(".fini") ||
      LinkConfig.getOptions().getDtFini().size())
    reserveOne(llvm::ELF::DT_FINI); // DT_FINI

  if (LinkModule.getSection(".preinit_array")) {
    reserveOne(llvm::ELF::DT_PREINIT_ARRAY);   // DT_PREINIT_ARRAY
    reserveOne(llvm::ELF::DT_PREINIT_ARRAYSZ); // DT_PREINIT_ARRAYSZ
  }

  if (LinkModule.getSection(".init_array")) {
    reserveOne(llvm::ELF::DT_INIT_ARRAY);   // DT_INIT_ARRAY
    reserveOne(llvm::ELF::DT_INIT_ARRAYSZ); // DT_INIT_ARRAYSZ
  }

  if (LinkModule.getSection(".fini_array")) {
    reserveOne(llvm::ELF::DT_FINI_ARRAY);   // DT_FINI_ARRAY
    reserveOne(llvm::ELF::DT_FINI_ARRAYSZ); // DT_FINI_ARRAYSZ
  }

  if (LinkModule.getSection(".hash"))
    reserveOne(llvm::ELF::DT_HASH); // DT_HASH

  if (LinkModule.getSection(".gnu.hash"))
    reserveOne(llvm::ELF::DT_GNU_HASH);

  if (Backend.getDynSymSection()) {
    reserveOne(llvm::ELF::DT_SYMTAB); // DT_SYMTAB
    reserveOne(llvm::ELF::DT_SYMENT); // DT_SYMENT
  }

  if (DynStr) {
    reserveOne(llvm::ELF::DT_STRTAB); // DT_STRTAB
    reserveOne(llvm::ELF::DT_STRSZ);  // DT_STRSZ
  }

  if (Backend.getGOTPLT() && Backend.getGOTPLT()->getSize() != 0) {
    assert(Backend.getGOTPLT()->hasVMA());
    reserveOne(llvm::ELF::DT_PLTGOT);
  }

  Backend.reserveTargetDynamicEntries();

  if (LinkModule.getSection(".rel.plt") || LinkModule.getSection(".rela.plt")) {
    reserveOne(llvm::ELF::DT_PLTREL);   // DT_PLTREL
    reserveOne(llvm::ELF::DT_JMPREL);   // DT_JMPREL
    reserveOne(llvm::ELF::DT_PLTRELSZ); // DT_PLTRELSZ
  }

  if (LinkModule.getSection(".rel.dyn")) {
    reserveOne(llvm::ELF::DT_REL);    // DT_REL
    reserveOne(llvm::ELF::DT_RELSZ);  // DT_RELSZ
    reserveOne(llvm::ELF::DT_RELENT); // DT_RELENT
  }

  if (LinkModule.getSection(".rela.dyn")) {
    reserveOne(llvm::ELF::DT_RELA);    // DT_RELA
    reserveOne(llvm::ELF::DT_RELASZ);  // DT_RELASZ
    reserveOne(llvm::ELF::DT_RELAENT); // DT_RELAENT
  }

  if (LinkConfig.getOptions().hasNow() &&
      !LinkConfig.getOptions().hasNewDTags())
    reserveOne(llvm::ELF::DT_BIND_NOW);

  const bool ShouldEmitTextRel =
      Backend.hasTextRel() || LinkConfig.getOptions().getTextRelocsAllowed();

  // All values for new flags go here.
  uint64_t dt_flags = 0x0;
  if (LinkConfig.getOptions().hasNow())
    dt_flags |= llvm::ELF::DF_BIND_NOW;
  if (LinkConfig.getOptions().getBsymbolic())
    dt_flags |= llvm::ELF::DF_SYMBOLIC;
  if (ShouldEmitTextRel)
    dt_flags |= llvm::ELF::DF_TEXTREL;
  if (Backend.hasStaticTLS() && LinkConfig.isSharedLibraryOrPIE())
    dt_flags |= llvm::ELF::DF_STATIC_TLS;

  if ((LinkConfig.getOptions().hasNewDTags() && dt_flags != 0x0) ||
      (dt_flags & llvm::ELF::DF_STATIC_TLS) != 0x0)
    reserveOne(llvm::ELF::DT_FLAGS);

  if (ShouldEmitTextRel)
    reserveOne(llvm::ELF::DT_TEXTREL);

  if (LinkConfig.getOptions().hasNow() ||
      LinkConfig.getOptions().hasNoDelete() ||
      LinkConfig.getOptions().hasGlobal() || LinkConfig.getOptions().isPIE())
    reserveOne(llvm::ELF::DT_FLAGS_1);

  if (ShouldEmitTextRel)
    reserveOne(llvm::ELF::DT_TEXTREL); // DT_TEXTREL

  // Reserve versioning dynamic tags only when symbol versioning is enabled.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (auto verSym = Backend.getGNUVerSymSection()) {
    if (verSym->getSize())
      reserveOne(llvm::ELF::DT_VERSYM);
  }

  if (auto verDef = Backend.getGNUVerDefSection()) {
    if (verDef->getSize()) {
      reserveOne(llvm::ELF::DT_VERDEF);
      reserveOne(llvm::ELF::DT_VERDEFNUM);
    }
  }

  if (auto verNeed = Backend.getGNUVerNeedSection()) {
    if (verNeed->getSize()) {
      reserveOne(llvm::ELF::DT_VERNEED);
      reserveOne(llvm::ELF::DT_VERNEEDNUM);
    }
  }
#endif

  reserveOne(llvm::ELF::DT_DEBUG); // for Debugging
  reserveOne(llvm::ELF::DT_NULL);  // for DT_NULL

  if (DynStr)
    Backend.getDynStrSection()->setSize(DynStr->getSize());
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
void ELFDynamic::applyEntries(GNULDBackend &Backend,
                              const ELFSection *DynStrSect,
                              const Module &LinkModule) {
  if (LinkConfig.isSharedLibraryOrPIE() &&
      LinkConfig.getOptions().getBsymbolic()) {
    applyOne(llvm::ELF::DT_SYMBOLIC, 0x0); // DT_SYMBOLIC
  }

  if (LinkModule.getSection(".init") &&
      !LinkConfig.getOptions().getDtInit().size())
    applyOne(llvm::ELF::DT_INIT,
             LinkModule.getSection(".init")->getAddr()); // DT_INIT
  else if (LinkConfig.getOptions().getDtInit().size()) {
    const LDSymbol *symbol = LinkModule.getNamePool().findSymbol(
        LinkConfig.getOptions().getDtInit());
    assert(nullptr != symbol);
    applyOne(llvm::ELF::DT_INIT, symbol->getValue());
  }

  if (LinkModule.getSection(".fini") &&
      !LinkConfig.getOptions().getDtFini().size())
    applyOne(llvm::ELF::DT_FINI,
             LinkModule.getSection(".fini")->getAddr()); // DT_FINI
  else if (LinkConfig.getOptions().getDtFini().size()) {
    const LDSymbol *symbol = LinkModule.getNamePool().findSymbol(
        LinkConfig.getOptions().getDtFini());
    assert(nullptr != symbol);
    applyOne(llvm::ELF::DT_FINI, symbol->getValue()); // DT_FINI
  }

  if (LinkModule.getSection(".preinit_array")) {
    // DT_PREINIT_ARRAY
    applyOne(llvm::ELF::DT_PREINIT_ARRAY,
             LinkModule.getSection(".preinit_array")->getAddr());
    // DT_PREINIT_ARRAYSZ
    applyOne(llvm::ELF::DT_PREINIT_ARRAYSZ,
             LinkModule.getSection(".preinit_array")->getSize());
  }

  if (LinkModule.getSection(".init_array")) {
    // DT_INIT_ARRAY
    applyOne(llvm::ELF::DT_INIT_ARRAY,
             LinkModule.getSection(".init_array")->getAddr());
    // DT_INIT_ARRAYSZ
    applyOne(llvm::ELF::DT_INIT_ARRAYSZ,
             LinkModule.getSection(".init_array")->getSize());
  }

  if (LinkModule.getSection(".fini_array")) {
    // DT_FINI_ARRAY
    applyOne(llvm::ELF::DT_FINI_ARRAY,
             LinkModule.getSection(".fini_array")->getAddr());
    // DT_FINI_ARRAYSZ
    applyOne(llvm::ELF::DT_FINI_ARRAYSZ,
             LinkModule.getSection(".fini_array")->getSize());
  }

  if (LinkModule.getSection(".hash"))
    applyOne(llvm::ELF::DT_HASH,
             LinkModule.getSection(".hash")->getAddr()); // DT_HASH

  if (LinkModule.getSection(".gnu.hash"))
    applyOne(llvm::ELF::DT_GNU_HASH,
             LinkModule.getSection(".gnu.hash")->getAddr());

  if (const ELFSection *DynSymSect = Backend.getDynSymSection()) {
    ELFSection *DynSymOut = DynSymSect->getOutputELFSection();
    uint64_t DynSymAddr = DynSymOut
                              ? (DynSymOut->getAddr() + DynSymSect->getOffset())
                              : DynSymSect->getAddr();
    applyOne(llvm::ELF::DT_SYMTAB, DynSymAddr);   // DT_SYMTAB
    applyOne(llvm::ELF::DT_SYMENT, getSymbolSize()); // DT_SYMENT
  }

  if (DynStrSect) {
    ELFSection *DynStrOut = DynStrSect->getOutputELFSection();
    uint64_t DynStrAddr = DynStrOut
                              ? (DynStrOut->getAddr() + DynStrSect->getOffset())
                              : DynStrSect->getAddr();
    uint64_t DynStrSize = DynStrSect->getSize();
    applyOne(llvm::ELF::DT_STRTAB, DynStrAddr); // DT_STRTAB
    applyOne(llvm::ELF::DT_STRSZ, DynStrSize);  // DT_STRSZ
  }

  if (ELFSection *GOTPLT = Backend.getGOTPLT())
    if (GOTPLT->getSize() != 0) {
      // DT_PLTGOT points at the reserved GOTPLT0 slot. The section's own
      // fragment list is empty after merge and its addr field is stale, so find
      // the slot by walking the output section.
      uint64_t PLTGOTAddr = GOTPLT->getAddr();
      if (const GOT *G = findGOTPLT0(GOTPLT->getOutputSection()))
        PLTGOTAddr = G->getAddr(LinkConfig.getDiagEngine());
      applyOne(llvm::ELF::DT_PLTGOT, PLTGOTAddr);
    }

  Backend.applyTargetDynamicEntries();

  if (LinkModule.getSection(".rel.plt")) {
    applyOne(llvm::ELF::DT_PLTREL, llvm::ELF::DT_REL); // DT_PLTREL
    applyOne(llvm::ELF::DT_JMPREL,
             LinkModule.getSection(".rel.plt")->getAddr()); // DT_JMPREL
    applyOne(llvm::ELF::DT_PLTRELSZ,
             LinkModule.getSection(".rel.plt")->getSize()); // DT_PLTRELSZ
  } else if (LinkModule.getSection(".rela.plt")) {
    applyOne(llvm::ELF::DT_PLTREL, llvm::ELF::DT_RELA); // DT_PLTREL
    applyOne(llvm::ELF::DT_JMPREL,
             LinkModule.getSection(".rela.plt")->getAddr()); // DT_JMPREL
    applyOne(llvm::ELF::DT_PLTRELSZ,
             LinkModule.getSection(".rela.plt")->getSize()); // DT_PLTRELSZ
  }

  if (LinkModule.getSection(".rel.dyn")) {
    applyOne(llvm::ELF::DT_REL,
             LinkModule.getSection(".rel.dyn")->getAddr()); // DT_REL
    applyOne(llvm::ELF::DT_RELSZ,
             LinkModule.getSection(".rel.dyn")->getSize()); // DT_RELSZ
    applyOne(llvm::ELF::DT_RELENT, relSize());        // DT_RELENT
  }

  if (LinkModule.getSection(".rela.dyn")) {
    applyOne(llvm::ELF::DT_RELA,
             LinkModule.getSection(".rela.dyn")->getAddr()); // DT_RELA
    applyOne(llvm::ELF::DT_RELASZ,
             LinkModule.getSection(".rela.dyn")->getSize()); // DT_RELASZ
    applyOne(llvm::ELF::DT_RELAENT, relaSize());       // DT_RELAENT
  }

  const bool ShouldEmitTextRel =
      Backend.hasTextRel() || LinkConfig.getOptions().getTextRelocsAllowed();

  if (ShouldEmitTextRel) {
    applyOne(llvm::ELF::DT_TEXTREL, 0x0); // DT_TEXTREL

    if (LinkConfig.getOptions().getWarnSharedTextrel() &&
        LinkConfig.isSharedLibraryOrPIE())
      LinkConfig.raise(Diag::warn_shared_textrel);
  }

  if (LinkConfig.getOptions().hasNow() &&
      !LinkConfig.getOptions().hasNewDTags())
    applyOne(llvm::ELF::DT_BIND_NOW, 1);

  // All values for new flags go here.
  uint64_t dt_flags = 0x0;
  if (LinkConfig.getOptions().getBsymbolic())
    dt_flags |= llvm::ELF::DF_SYMBOLIC;
  if (LinkConfig.getOptions().hasNow())
    dt_flags |= llvm::ELF::DF_BIND_NOW;
  if (ShouldEmitTextRel)
    dt_flags |= llvm::ELF::DF_TEXTREL;
  if (Backend.hasStaticTLS() && LinkConfig.isSharedLibraryOrPIE())
    dt_flags |= llvm::ELF::DF_STATIC_TLS;

  if ((LinkConfig.getOptions().hasNewDTags() && dt_flags != 0x0) ||
      (dt_flags & llvm::ELF::DF_STATIC_TLS) != 0)
    applyOne(llvm::ELF::DT_FLAGS, dt_flags);

  uint64_t dt_flags_1 = 0x0;
  if (LinkConfig.getOptions().isPIE())
    dt_flags_1 |= llvm::ELF::DF_1_PIE;
  if (LinkConfig.getOptions().hasNow())
    dt_flags_1 |= llvm::ELF::DF_1_NOW;
  if (LinkConfig.isSharedLibraryOrPIE()) {
    if (LinkConfig.getOptions().hasNoDelete())
      dt_flags_1 |= llvm::ELF::DF_1_NODELETE;
  }
  if (LinkConfig.getOptions().hasGlobal())
    dt_flags_1 |= llvm::ELF::DF_1_GLOBAL;
  if (dt_flags_1 != 0x0)
    applyOne(llvm::ELF::DT_FLAGS_1, dt_flags_1);

  // Apply versioning dynamic tags only when symbol versioning is enabled.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (ELFSection *S = Backend.getGNUVerSymSection()) {
    if (S->getSize())
      applyOne(llvm::ELF::DT_VERSYM, S->getAddr());
  }

  if (ELFSection *S = Backend.getGNUVerDefSection()) {
    if (S->getSize()) {
      applyOne(llvm::ELF::DT_VERDEF, S->getAddr());
      // Def count equals section sh_info
      applyOne(llvm::ELF::DT_VERDEFNUM, S->getInfo());
    }
  }

  if (ELFSection *S = Backend.getGNUVerNeedSection()) {
    if (S->getSize()) {
      applyOne(llvm::ELF::DT_VERNEED, S->getAddr());
      GNUVerNeedFragment *F = Backend.getGNUVerNeedFragment();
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
  NeededEntries.push_back({0, 0});
  return &NeededEntries.back();
}

/// emit
void ELFDynamic::emit(const ELFSection &Section, MemoryRegion &Region) const {
  if (Region.size() < Section.getSize()) {
    llvm::report_fatal_error(llvm::Twine("the given memory is smaller") +
                             llvm::Twine(" than the section's demand.\n"));
  }

  uint8_t *address = Region.begin();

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

  for (const DynEntry &E : NeededEntries)
    writeEntry(E);
  for (const DynEntry &E : DynamicEntries)
    writeEntry(E);
}

void ELFDynamic::applySoname(uint64_t StringTableIndex) {
  if (LinkConfig.getPrinter()->traceDynamicLinking())
    LinkConfig.raise(Diag::trace_set_soname)
        << LinkConfig.getOptions().getSOName();
  applyOne(llvm::ELF::DT_SONAME, StringTableIndex); // DT_SONAME
}
