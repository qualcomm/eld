//===- DynamicELFReader.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/DynamicELFReader.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Input/ELFDynObjectFile.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include <string>
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "llvm/BinaryFormat/ELF.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#endif

namespace eld {
template <class ELFT>
DynamicELFReader<ELFT>::DynamicELFReader(LinkerConfig &Config, Module &module,
                                         InputFile &inputFile,
                                         plugin::DiagnosticEntry &diagEntry)
    : ELFReader<ELFT>(Config, module, inputFile, diagEntry) {}

template <class ELFT>
eld::Expected<std::unique_ptr<DynamicELFReader<ELFT>>>
DynamicELFReader<ELFT>::Create(LinkerConfig &Config, Module &module,
                               InputFile &inputFile) {
  plugin::DiagnosticEntry diagEntry;
  DynamicELFReader<ELFT> reader =
      DynamicELFReader<ELFT>(Config, module, inputFile, diagEntry);
  if (diagEntry)
    return std::make_unique<plugin::DiagnosticEntry>(diagEntry);
  return std::make_unique<DynamicELFReader<ELFT>>(reader);
}

template <class ELFT> void DynamicELFReader<ELFT>::setSymbolsAliasInfo() {
  ASSERT(this->getSourceInput().isDynamicLibrary(),
         "'setSymbolsAliasInfo' must only be called for dynamic libraries!");
  ELFDynObjectFile *EDynObjFile =
      llvm::cast<ELFDynObjectFile>(&(this->getSourceInput()));
  llvm::DenseMap<uint64_t, std::vector<LDSymbol *>> dynObjAliasSymbolMap;
  llvm::DenseMap<uint64_t, LDSymbol *> dynObjGlobalSymbolMap;
  for (LDSymbol *sym : EDynObjFile->getSymbols()) {
    // Skip symbols that are not defined.
    if (sym->getDesc() != ResolveInfo::Define)
      continue;
    // Skip local symbols and Absolute symbols.
    if (sym->getBinding() == ResolveInfo::Local ||
        sym->getBinding() == ResolveInfo::Absolute)
      continue;
    // Check if the symbol is an alias symbol of some other symbol.The alias
    // symbols are usually defined as OBJECT|WEAK
    bool mayAlias = false;
    if ((sym->getBinding() == ResolveInfo::Weak) &&
        (sym->getType() == ResolveInfo::Object))
      mayAlias = true;
    if (mayAlias)
      dynObjAliasSymbolMap[sym->getValue()].push_back(sym);
    else
      dynObjGlobalSymbolMap[sym->getValue()] = sym;
  }
  ELFReader<ELFT>::processAndReportSymbolAliases(dynObjAliasSymbolMap,
                                                 dynObjGlobalSymbolMap);
}

template <class ELFT>
eld::Expected<bool> DynamicELFReader<ELFT>::readSymbols() {
  auto expReadSymbols = ELFReader<ELFT>::readSymbols();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSymbols);
  // setSymbolsAliasInfo();
  return true;
}

template <class ELFT>
eld::Expected<bool> DynamicELFReader<ELFT>::readDynamic() {
  ASSERT(this->LLVMELFFile, "LLVMELFFile must be initialized!");
  ASSERT(this->RawSectionHeaders, "RawSectionHeaders must be initialized!");

  ELFDynObjectFile *dynObjFile =
      llvm::cast<ELFDynObjectFile>(&(this->getSourceInput()));
  ELFSection *dynamicSect = dynObjFile->getDynamic();
  if (!dynamicSect) {
    return std::make_unique<plugin::DiagnosticEntry>(
        plugin::DiagnosticEntry(Diag::err_cannot_read_section, {".dynamic"}));
  }
  const typename ELFReader<ELFT>::Elf_Shdr &rawDynSectHdr =
      (*(this->RawSectionHeaders))[dynamicSect->getIndex()];
  llvm::Expected<llvm::StringRef> expDynStrTab =
      this->LLVMELFFile->getLinkAsStrtab(rawDynSectHdr);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expDynStrTab);

  llvm::StringRef dynStrTab = expDynStrTab.get();

  llvm::Expected<typename ELFReader<ELFT>::Elf_Dyn_Range> expDynamicEntries =
      this->LLVMELFFile->dynamicEntries();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expDynamicEntries);

  bool hasSOName = false;

  for (typename ELFReader<ELFT>::Elf_Dyn dynamic : expDynamicEntries.get()) {
    typename ELFReader<ELFT>::intX_t dTag{dynamic.getTag()};
    typename ELFReader<ELFT>::uintX_t dVal{dynamic.getVal()};
    switch (dTag) {
    case llvm::ELF::DT_SONAME:
      ASSERT(dVal < dynStrTab.size(), "invalid tag value!");
      dynObjFile->setSOName(
          sys::fs::Path(dynStrTab.data() + dVal).filename().getNativePath());
      hasSOName = true;
      break;
    case llvm::ELF::DT_NEEDED:
      // TODO:
      break;
    case llvm::ELF::DT_NULL:
    default:
      break;
    }
  }

  // if there is no SONAME in .dynamic, then set it from input path
  if (!hasSOName)
    dynObjFile->setSOName(dynObjFile->getFallbackSOName());
  return true;
}

template <class ELFT>
eld::Expected<bool> DynamicELFReader<ELFT>::readSectionHeaders() {
  if (!this->RawSectionHeaders)
    LLVMEXP_EXTRACT_AND_CHECK(*this->getConfig().getDiagEngine(),
                              this->RawSectionHeaders,
                              this->LLVMELFFile->sections());
  if (this->RawSectionHeaders->empty())
    return true;

  /// Create all sections, including the first null section.
  // FIXME: We probably do not need to create section headers objects
  // for sections in shared libraries.
  for (const typename ELFReader<ELFT>::Elf_Shdr &rawSectHdr :
       this->RawSectionHeaders.value()) {
    eld::Expected<ELFSection *> expSection = this->createSection(rawSectHdr);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expSection);
    ELFSection *S = expSection.value();
    this->setSectionInInputFile(S, rawSectHdr);
    this->setSectionAttributes(S, rawSectHdr);
  }

  this->setLinkInfoAttributes();

  auto expReadDyn = readDynamic();

  if (!expReadDyn)
    return std::move(expReadDyn);

  auto &PM = this->getModule().getPluginManager();
  if (!PM.callVisitSectionsHook(this->getSourceInput()))
    return false;

  return true;
}

template <class ELFT>
eld::Expected<ELFSection *> DynamicELFReader<ELFT>::createSection(
    typename ELFReader<ELFT>::Elf_Shdr rawSectHdr) {
  eld::Expected<std::string> expSectionName = this->getSectionName(rawSectHdr);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expSectionName);
  std::string sectionName = expSectionName.value();

  // Setup all section properties.
  LinkerSectionKind kind = this->classifySectionKind(rawSectHdr, sectionName);

  if (kind == LinkerSectionKind::Error)
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::err_unsupported_section,
        {sectionName, std::to_string(rawSectHdr.sh_type)}));

  ELFSection *section =
      this->getModule().getScript().getSectionMap().createELFSection(
          sectionName, kind, rawSectHdr.sh_type, rawSectHdr.sh_flags,
          rawSectHdr.sh_entsize);

  return section;
}

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
template <class ELFT>
void DynamicELFReader<ELFT>::setSectionInInputFile(
    ELFSection *S, typename ELFReader<ELFT>::Elf_Shdr RawSectHdr) {
  ELFReader<ELFT>::setSectionInInputFile(S, RawSectHdr);
  ELFDynObjectFile *DynObjFile =
      llvm::cast<ELFDynObjectFile>(&this->getSourceInput());

  switch (RawSectHdr.sh_type) {
  case llvm::ELF::SHT_GNU_verdef:
    DynObjFile->setVerDefSection(S);
    break;
  case llvm::ELF::SHT_GNU_verneed:
    DynObjFile->setVerNeedSection(S);
    break;
  case llvm::ELF::SHT_GNU_versym:
    DynObjFile->setVerSymSection(S);
    break;
  case llvm::ELF::SHT_STRTAB:
    if (S->getName() == ".dynstr")
      DynObjFile->setDynStrTabSection(S);
  }
}

template <class ELFT>
eld::Expected<void> DynamicELFReader<ELFT>::readSections() {
  ELFDynObjectFile *DynObjFile =
      llvm::cast<ELFDynObjectFile>(&this->getSourceInput());
  if (DynObjFile->getVerDefSection()) {
    auto expReadVerDef = readVerDefSection();
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadVerDef);
  }
  if (DynObjFile->getVerNeedSection()) {
    auto expReadVerNeed = readVerNeedSection();
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadVerNeed);
  }
  if (DynObjFile->getVerSymSection()) {
    auto expReadVerSym = readVerSymSection();
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadVerSym);
  }
  return {};
}

template <class ELFT>
eld::Expected<void> DynamicELFReader<ELFT>::readVerDefSection() {
  ELFDynObjectFile *DynObjFile =
      llvm::cast<ELFDynObjectFile>(&this->getSourceInput());
  const ELFSection *S = DynObjFile->getVerDefSection();

  if (this->getModule().getPrinter()->traceSymbolVersioning())
    this->getConfig().raise(Diag::trace_reading_symbol_versioning_section)
        << this->getSourceInput().getInput()->decoratedPath() << S->getName();

  ASSERT(S->getType() == llvm::ELF::SHT_GNU_verdef,
         "S must be SHT_GNU_verdef section");
  std::vector<const void *> Verdefs;
  const uint8_t *Verdef =
      reinterpret_cast<const uint8_t *>(S->getContents().data());
  for (unsigned i = 0, e = S->getInfo(); i < e; ++i) {
    auto *CurVerDef = reinterpret_cast<const typename ELFT::Verdef *>(Verdef);
    Verdef += CurVerDef->vd_next;
    unsigned CurVerDefIndex = CurVerDef->vd_ndx;
    if (CurVerDefIndex >= Verdefs.size())
      Verdefs.resize(CurVerDefIndex + 1);
    Verdefs[CurVerDefIndex] = CurVerDef;
  }
  DynObjFile->setVerDefs(std::move(Verdefs));
  return {};
}

template <class ELFT>
eld::Expected<void> DynamicELFReader<ELFT>::readVerNeedSection() {
  ELFDynObjectFile *DynObjFile =
      llvm::cast<ELFDynObjectFile>(&this->getSourceInput());
  const ELFSection *S = DynObjFile->getVerNeedSection();

  if (this->getModule().getPrinter()->traceSymbolVersioning())
    this->getConfig().raise(Diag::trace_reading_symbol_versioning_section)
        << this->getSourceInput().getInput()->decoratedPath() << S->getName();

  ASSERT(S->getType() == llvm::ELF::SHT_GNU_verneed,
         "S must be SHT_GNU_verneed section");
  std::vector<uint32_t> VerNeeds;
  const uint8_t *VerNeedBuf =
      reinterpret_cast<const uint8_t *>(S->getContents().data());
  for (unsigned i = 0, e = S->getInfo(); i < e; ++i) {
    auto *CurVerNeed =
        reinterpret_cast<const typename ELFT::Verneed *>(VerNeedBuf);
    const uint8_t *VernAuxBuf = VerNeedBuf + CurVerNeed->vn_aux;
    for (unsigned j = 0; j != CurVerNeed->vn_cnt; ++j) {
      auto *CurVernAux =
          reinterpret_cast<const typename ELFT::Vernaux *>(VernAuxBuf);
      uint16_t VersionIdentifier =
          CurVernAux->vna_other & llvm::ELF::VERSYM_VERSION;
      if (VersionIdentifier >= VerNeeds.size())
        VerNeeds.resize(VersionIdentifier + 1);
      VerNeeds[VersionIdentifier] = CurVernAux->vna_name;
      VernAuxBuf += CurVernAux->vna_next;
    }
    VerNeedBuf += CurVerNeed->vn_next;
  }
  DynObjFile->setVerNeeds(std::move(VerNeeds));
  return {};
}

template <class ELFT>
eld::Expected<void> DynamicELFReader<ELFT>::readVerSymSection() {
  ELFDynObjectFile *DynObjFile =
      llvm::cast<ELFDynObjectFile>(&this->getSourceInput());
  const ELFSection *S = DynObjFile->getVerSymSection();

  if (this->getModule().getPrinter()->traceSymbolVersioning())
    this->getConfig().raise(Diag::trace_reading_symbol_versioning_section)
        << this->getSourceInput().getInput()->decoratedPath() << S->getName();

  ASSERT(S->getType() == llvm::ELF::SHT_GNU_versym,
         "S must be SHT_GNU_versym section");
  std::vector<uint16_t> VerSyms;
  typename ELFReader<ELFT>::Elf_Shdr RawSectHdr =
      this->RawSectionHeaders.value()[S->getIndex()];
  llvm::Expected<llvm::ArrayRef<typename ELFReader<ELFT>::Elf_Versym>>
      ExpRawVerSym = this->LLVMELFFile->template getSectionContentsAsArray<
          typename ELFReader<ELFT>::Elf_Versym>(RawSectHdr);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    ExpRawVerSym);
  llvm::ArrayRef<typename ELFReader<ELFT>::Elf_Versym> RawVerSym =
      std::move(ExpRawVerSym.get());
  VerSyms.resize(RawVerSym.size());
  for (size_t i = 0; i < RawVerSym.size(); ++i)
    VerSyms[i] = RawVerSym[i].vs_index;
  DynObjFile->setVerSyms(std::move(VerSyms));
  return {};
}
#endif

template class DynamicELFReader<llvm::object::ELF32LE>;
template class DynamicELFReader<llvm::object::ELF64LE>;
} // namespace eld
