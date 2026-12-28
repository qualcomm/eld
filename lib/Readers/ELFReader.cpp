//===- ELFReader.cpp-------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/ELFReader.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ELFFileBase.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/InputFile.h"
#include "eld/Input/ObjectFile.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/Compression.h"
#include "llvm/Support/Error.h"
#include <string>

namespace eld {

template <class ELFT>
ELFReader<ELFT>::ELFReader(LinkerConfig &Config, Module &module,
                           InputFile &inputFile,
                           plugin::DiagnosticEntry &diagEntry)
    : ELFReaderBase(Config, module, inputFile),
      LLVMELFFile(createLLVMELFFile(diagEntry)) {}

template <class ELFT>
std::optional<llvm::object::ELFFile<ELFT>>
ELFReader<ELFT>::createLLVMELFFile(plugin::DiagnosticEntry &diagEntry) const {
  llvm::Expected<llvm::object::ELFFile<ELFT>> exp =
      llvm::object::ELFFile<ELFT>::create(
          this->getSourceInput().getInput()->getMemoryBufferRef().getBuffer());
  if (!exp) {
    diagEntry =
        this->getConfig().getDiagEngine()->convertToDiagEntry(exp.takeError());
    return {};
  }
  return exp.get();
}

template <class ELFT> bool ELFReader<ELFT>::hasExecutableSections() const {
  auto SectionsOrErr = LLVMELFFile->sections();
  ASSERT(SectionsOrErr, std::string("Invalid ELF file ") +
                            this->getSourceInput().getInput()->decoratedPath());
  for (const auto &Sec : *SectionsOrErr) {
    if (Sec.sh_flags & llvm::ELF::SHF_EXECINSTR)
      return true;
  }
  return false;
}

template <class ELFT> uint16_t ELFReader<ELFT>::getMachine() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  const Elf_Ehdr &elfHeader = LLVMELFFile->getHeader();
  return elfHeader.e_machine;
}

template <class ELFT>
eld::Expected<std::string>
ELFReader<ELFT>::getSectionName(Elf_Shdr rawSectHdr) {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");

  llvm::Expected<llvm::StringRef> expSectName =
      LLVMELFFile->getSectionName(rawSectHdr);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expSectName);
  llvm::StringRef sectionName = expSectName.get();
  return sectionName.str();
}

template <class ELFT>
LinkerSectionKind
ELFReader<ELFT>::classifySectionKind(Elf_Shdr rawSectHdr,
                                     llvm::StringRef sectionName) {
  LinkerConfig &config = this->getConfig();
  bool isPartialLink = config.isLinkPartial();

  if (rawSectHdr.sh_flags & llvm::ELF::SHF_EXCLUDE)
    return LinkerSectionKind::Discard;

  if (!isPartialLink || !(rawSectHdr.sh_flags & llvm::ELF::SHF_GROUP)) {
    if ((rawSectHdr.sh_flags & llvm::ELF::SHF_MASKPROC) ||
        (rawSectHdr.sh_flags & llvm::ELF::SHF_MASKOS))
      return LinkerSectionKind::Target;
  }

  bool isSectionMergeStrings = (rawSectHdr.sh_flags & llvm::ELF::SHF_MERGE) &&
                               (rawSectHdr.sh_flags & llvm::ELF::SHF_STRINGS);

  if (config.getOptions().getStripDebug()) {
    if (sectionName.starts_with(".debug") ||
        sectionName.starts_with(".zdebug") ||
        sectionName.starts_with(".line") || sectionName.starts_with(".stab"))
      return LinkerSectionKind::Ignore;
  }

  if (isSectionMergeStrings && rawSectHdr.sh_addralign == 1 &&
      rawSectHdr.sh_entsize == 1 && !isPartialLink)
    return LinkerSectionKind::MergeStr;

  if (isPartialLink && rawSectHdr.sh_entsize <= 1) {
    if (isSectionMergeStrings && sectionName == ".comment")
      return LinkerSectionKind::MergeStr;
  }

  if (sectionName.starts_with(".debug") || sectionName.starts_with(".zdebug") ||
      sectionName.starts_with(".line") || sectionName.starts_with(".stab"))
    return LinkerSectionKind::Debug;

  if (sectionName == ".note.gnu.property")
    return LinkerSectionKind::GNUProperty;
  if (sectionName == ".hexagon.attributes")
    return LinkerSectionKind::Target;

  if (sectionName.starts_with(".note.qc.timing"))
    return LinkerSectionKind::Timing;
  if (sectionName.starts_with(".comment"))
    return LinkerSectionKind::MetaData;
  if (sectionName.starts_with(".interp") || sectionName.starts_with(".dynamic"))
    return LinkerSectionKind::Note;
  if (sectionName.starts_with(".eh_frame_hdr"))
    return LinkerSectionKind::EhFrameHdr;
  if (sectionName.starts_with(".gcc_except_table"))
    return LinkerSectionKind::GCCExceptTable;
  if (sectionName.starts_with(".eh_frame"))
    return LinkerSectionKind::EhFrame;
  if (sectionName == ".sframe" ||
      rawSectHdr.sh_type == llvm::ELF::SHT_GNU_SFRAME)
    return LinkerSectionKind::SFrame;
  if (sectionName.starts_with(".note.GNU-stack"))
    return LinkerSectionKind::StackNote;
  if (sectionName.starts_with(".gnu.linkonce"))
    return LinkerSectionKind::LinkOnce;

  if (sectionName == ".note.gnu.build-id" ||
      sectionName == ".note.qc.reloc.section.map" ||
      sectionName == ".note.llvm.callgraph" || sectionName == ".llvm_addrsig")
    return LinkerSectionKind::Discard;

  switch (rawSectHdr.sh_type) {
  case llvm::ELF::SHT_NULL:
    return LinkerSectionKind::Null;
  case llvm::ELF::SHT_INIT_ARRAY:
  case llvm::ELF::SHT_FINI_ARRAY:
  case llvm::ELF::SHT_PREINIT_ARRAY:
  case llvm::ELF::SHT_PROGBITS:
  case llvm::ELF::SHT_NOBITS:
    return LinkerSectionKind::Regular;
  case llvm::ELF::SHT_SYMTAB:
  case llvm::ELF::SHT_DYNSYM:
  case llvm::ELF::SHT_STRTAB:
  case llvm::ELF::SHT_HASH:
  case llvm::ELF::SHT_DYNAMIC:
  case llvm::ELF::SHT_SYMTAB_SHNDX:
    return LinkerSectionKind::NamePool;
  case llvm::ELF::SHT_RELA:
  case llvm::ELF::SHT_REL:
  case llvm::ELF::SHT_RELR:
    return LinkerSectionKind::Relocation;
  case llvm::ELF::SHT_NOTE:
    return LinkerSectionKind::Note;
  case llvm::ELF::SHT_GROUP:
    return LinkerSectionKind::Group;
  case llvm::ELF::SHT_GNU_versym:
  case llvm::ELF::SHT_GNU_verdef:
  case llvm::ELF::SHT_GNU_verneed:
    return LinkerSectionKind::Version;
  case llvm::ELF::SHT_SHLIB:
    return LinkerSectionKind::Target;
  default:
    if ((rawSectHdr.sh_type >= llvm::ELF::SHT_LOPROC &&
         rawSectHdr.sh_type <= llvm::ELF::SHT_HIPROC) ||
        (rawSectHdr.sh_type >= llvm::ELF::SHT_LOOS &&
         rawSectHdr.sh_type <= llvm::ELF::SHT_HIOS) ||
        (rawSectHdr.sh_type >= llvm::ELF::SHT_LOUSER &&
         rawSectHdr.sh_type <= llvm::ELF::SHT_HIUSER))
      return LinkerSectionKind::Target;
    return LinkerSectionKind::Error;
  }
}

template <class ELFT>
void ELFReader<ELFT>::setSectionAttributes(ELFSection *S, Elf_Shdr rawSectHdr) {
  S->setAddrAlign(rawSectHdr.sh_addralign);
  S->setSize(rawSectHdr.sh_size);
  S->setOffset(rawSectHdr.sh_offset);
  S->setInfo(rawSectHdr.sh_info);
  S->setAddr(rawSectHdr.sh_addr);
  S->setInputFile(&getSourceInput());
}

template <class ELFT>
void ELFReader<ELFT>::setSectionInInputFile(ELFSection *S,
                                            Elf_Shdr rawSectHdr) {
  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&getSourceInput());
  bool isDynObj = getSourceInput().isDynamicLibrary();

  switch (rawSectHdr.sh_type) {
  case llvm::ELF::SHT_DYNAMIC:
    EFileBase->setDynamic(S);
    break;
  case llvm::ELF::SHT_DYNSYM:
    EFileBase->setSymbolTable(S);
    break;
  case llvm::ELF::SHT_SYMTAB:
    if (!isDynObj)
      EFileBase->setSymbolTable(S);
    break;
  case llvm::ELF::SHT_SYMTAB_SHNDX:
    EFileBase->setExtendedSymbolTable(S);
    break;
  case llvm::ELF::SHT_STRTAB:
    EFileBase->setStringTable(S);
    break;
  default:
    break;
  }

  bool ReadFatLTOSections = this->getConfig().getOptions().hasFatLTOObjects();
  if (!isDynObj && ELFSection::shouldReadEmbeddedBitcodeSection(
                       S->getName(), ReadFatLTOSections)) {
    ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(&getSourceInput());
    EObj->setLLVMBCSection(S);
  }

  EFileBase->addSection(S);
}

template <class ELFT> bool ELFReader<ELFT>::setLinkInfoAttributes() {
  ASSERT(LLVMELFFile.has_value(), "LLVMELFFile must be initialized!");
  ASSERT(RawSectionHeaders.has_value(),
         "RawSectionHeaders must be initialized!");

  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&getSourceInput());
  for (std::size_t i = 0; i < RawSectionHeaders->size(); ++i) {
    ELFSection *S = llvm::cast<ELFSection>(EFileBase->getSection(i));
    Elf_Shdr rawSectHdr = (*RawSectionHeaders)[i];
    if (rawSectHdr.sh_link != 0x0 || rawSectHdr.sh_info != 0x0) {
      if (S->isRelocationKind())
        S->setLink(EFileBase->getELFSection(rawSectHdr.sh_info));
      else
        S->setLink(EFileBase->getELFSection(rawSectHdr.sh_link));
      if (S->isLinkOrder())
        EFileBase->addDependentSection(
            EFileBase->getELFSection(rawSectHdr.sh_link), S);
    }
  }
  return true;
}

template <class ELFT>
void ELFReader<ELFT>::processAndReportSymbolAliases(
    const AliasMap &DynObjAliasSymbolMap,
    const GlobalSymbolMap &DynObjGlobalSymbolMap) const {
  if (DynObjAliasSymbolMap.empty())
    return;
  for (auto &alias : DynObjAliasSymbolMap) {
    auto globalSym = DynObjGlobalSymbolMap.find(alias.first);
    if (globalSym == DynObjGlobalSymbolMap.end())
      continue;
    std::vector<std::string> aliasNames;
    for (auto &aliasSyms : alias.second) {
      aliasNames.push_back(aliasSyms->getResolveInfo()->getNameData());
      aliasSyms->getResolveInfo()->setAlias(
          globalSym->second->getResolveInfo());
    }
    if (!aliasNames.empty())
      this->getConfig().raise(Diag::verbose_symbol_has_aliases)
          << globalSym->second->getResolveInfo()->getDecoratedName(
                 this->getConfig().getOptions().shouldDemangle())
          << globalSym->second->getResolveInfo()
                 ->getResolvedOrigin()
                 ->getInput()
                 ->decoratedPath()
          << llvm::join(aliasNames.begin(), aliasNames.end(), ", ");
  }
}

template <class ELFT> eld::Expected<bool> ELFReader<ELFT>::checkFlags() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  GNULDBackend &backend = getModule().getBackend();
  Elf_Ehdr elfHeader = LLVMELFFile->getHeader();
  return backend.getInfo().checkFlags(elfHeader.e_flags, &getSourceInput(),
                                      hasExecutableSections());
}

template <class ELFT>
const typename ELFReader<ELFT>::Elf_Shdr *
ELFReader<ELFT>::findSection(llvm::ArrayRef<Elf_Shdr> sections, uint32_t type) {
  for (const Elf_Shdr &section : sections) {
    if (section.sh_type == type)
      return &section;
  }
  return nullptr;
}

template <class ELFT>
eld::Expected<uint32_t> ELFReader<ELFT>::getExtendedSymTabIdx(Elf_Sym rawSym,
                                                              uint32_t symIdx) {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  ASSERT(RawSectionHeaders, "RawSectionHeaders must be initialized!");
  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&getSourceInput());

  ASSERT(EFileBase->getExtendedSymbolTable(),
         "Extended symbol table must be present!");

  std::size_t extendedSymTabSecIdx =
      EFileBase->getExtendedSymbolTable()->getIndex();
  const Elf_Shdr &rawExtendedSymTabSec =
      (*RawSectionHeaders)[extendedSymTabSecIdx];
  llvm::Expected<llvm::ArrayRef<Elf_Word>> expExtendedSymTab =
      LLVMELFFile->template getSectionContentsAsArray<Elf_Word>(
          rawExtendedSymTabSec);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expExtendedSymTab);
  llvm::ArrayRef<Elf_Word> extendedSymTab = expExtendedSymTab.get();
  llvm::Expected<uint32_t> expIdx =
      llvm::object::getExtendedSymbolTableIndex<ELFT>(rawSym, symIdx,
                                                      extendedSymTab);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(), expIdx);
  return expIdx.get();
}

template <class ELFT>
eld::Expected<LDSymbol *>
ELFReader<ELFT>::createSymbol(llvm::StringRef stringTable, Elf_Sym rawSym,
                              std::size_t idx) {
  GNULDBackend &backend = getModule().getBackend();
  IRBuilder &builder = *getModule().getIRBuilder();
  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&getSourceInput());

  bool is_ordinary = true;
  // FIXME: Instead of checking this when creating each symbol (which can be
  // relatively expensive as there can be too many symbols), can we instead set
  // this using 'e_shnum'? Or perhaps, by seeing if there is any entry in
  // section of type SHT_SYMTAB_SHNDX?
  if (rawSym.st_shndx == llvm::ELF::SHN_XINDEX) {
    EFileBase->setHasHighSectionCount();
    is_ordinary = false;
  }

  eld::Expected<uint32_t> expShndx = computeShndx(rawSym, idx);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expShndx);
  uint32_t st_shndx = expShndx.value();

  // get section
  ELFSection *section = EFileBase->getELFSection(st_shndx);
  // get ld_type
  ResolveInfo::Type ldType = getSymbolType(rawSym.st_info, st_shndx);
  // All File symbols are absolute symbols.
  if (ldType == ResolveInfo::File)
    section = nullptr;
  ResolveInfo::Desc ldDesc = getSymbolDesc(
      backend, st_shndx, rawSym.st_info >> 4, getSourceInput(), is_ordinary);
  ResolveInfo::Binding ldBinding =
      getSymbolBinding((rawSym.st_info >> 4), st_shndx, *EFileBase);
  uint64_t ldValue = rawSym.st_value;
  ResolveInfo::Visibility ldVis =
      static_cast<ResolveInfo::Visibility>(rawSym.st_other);
  // get ld_name
  eld::Expected<llvm::StringRef> expSymName =
      computeSymbolName(rawSym, section, stringTable, st_shndx, ldType);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expSymName);
  llvm::StringRef ldName = expSymName.value();

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (parseVersionedName(ldName).IsMalformed) {
    this->getConfig().raise(Diag::error_malformed_versioned_symbol_name)
        << getSourceInput().getInput()->decoratedPath() << ldName;
    return static_cast<LDSymbol *>(nullptr);
  }
#endif

  if (section && ldType != ResolveInfo::Section)
    section->setWanted(true);

  bool isPostLTOPhase = backend.getModule().isPostLTOPhase();
  LDSymbol *sym = builder.addSymbol(
      getSourceInput(), ldName.str(), ldType, ldDesc, ldBinding, rawSym.st_size,
      ldValue, section, ldVis, isPostLTOPhase, st_shndx, idx);
  eld::Expected<bool> expVerifySym = verifySymbol(sym);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expVerifySym);
  return sym;
}

template <class ELFT> eld::Expected<bool> ELFReader<ELFT>::readSymbols() {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  if (!RawSectionHeaders)
    LLVMEXP_EXTRACT_AND_CHECK(*this->getConfig().getDiagEngine(),
                              RawSectionHeaders, LLVMELFFile->sections());
  ASSERT(RawSectionHeaders, "RawSectionHeaders must be initialized!");

  IRBuilder &builder = *getModule().getIRBuilder();
  LinkerConfig &config = this->getConfig();

  const Elf_Shdr *symTabSec = findSection(
      RawSectionHeaders.value(),
      (getSourceInput().getKind() == InputFile::InputFileKind::ELFDynObjFileKind
           ? llvm::ELF::SHT_DYNSYM
           : llvm::ELF::SHT_SYMTAB));
  if (!symTabSec)
    return true;
  auto expElfSyms = LLVMELFFile->symbols(symTabSec);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expElfSyms);
  llvm::ArrayRef<Elf_Sym> elfSyms = expElfSyms.get();

  llvm::Expected<llvm::StringRef> expStrTab =
      LLVMELFFile->getStringTableForSymtab(*symTabSec);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                    expStrTab)
  llvm::StringRef strTab = expStrTab.get();

  if (builder.getModule().getPrinter()->traceSymbols())
    config.raise(Diag::process_file)
        << getSourceInput().getInput()->decoratedPath();

  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&getSourceInput());

  // skip the first nullptr symbol
  EFileBase->addSymbol(LDSymbol::null());

  for (size_t idx = 1; idx < elfSyms.size(); ++idx) {
    const Elf_Sym &rawSym = elfSyms[idx];
    llvm::Expected<llvm::StringRef> expLdName = rawSym.getName(strTab);
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                      expLdName);
    eld::Expected<LDSymbol *> expSym = createSymbol(strTab, rawSym, idx);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expSym);
  }
  return true;
}

template <class ELFT> std::string ELFReader<ELFT>::getFlagString() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  GNULDBackend &backend = getModule().getBackend();
  Elf_Ehdr elfHeader = LLVMELFFile->getHeader();
  return backend.getInfo().flagString(elfHeader.e_flags);
}

template <class ELFT> void ELFReader<ELFT>::recordInputActions() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  LayoutInfo *layoutInfo = getModule().getLayoutInfo();
  if (layoutInfo) {
    std::string flagStr = getFlagString();
    if (!flagStr.empty()) {
      flagStr = "[" + flagStr + "]";
      layoutInfo->recordInputActions(LayoutInfo::Load,
                                     getSourceInput().getInput(), flagStr);
    }
  }
}

template <class ELFT> bool ELFReader<ELFT>::checkMachine() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  GNULDBackend &backend = getModule().getBackend();
  const Elf_Ehdr &elfHeader = LLVMELFFile->getHeader();
  return elfHeader.e_machine == backend.getInfo().machine();
}

template <class ELFT> bool ELFReader<ELFT>::checkClass() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  GNULDBackend &backend = getModule().getBackend();
  const Elf_Ehdr &elfHeader = LLVMELFFile->getHeader();
  return elfHeader.e_ident[llvm::ELF::EI_CLASS] == backend.getInfo().ELFClass();
}

template <class ELFT> void ELFReader<ELFT>::checkOSABI() const {
  ASSERT(LLVMELFFile, "LLVMELFFile must be initialized!");
  GNULDBackend &backend = getModule().getBackend();
  const Elf_Ehdr &elfHeader = LLVMELFFile->getHeader();
  backend.getInfo().setOSABI(this->getSourceInput(),
                             elfHeader.e_ident[llvm::ELF::EI_OSABI]);
}

template <class ELFT>
eld::Expected<bool> ELFReader<ELFT>::isCompatible() const {
  const InputFile &inputFile = this->getSourceInput();
  LinkerConfig &config = this->getConfig();
  bool WarnMismatch = config.getOptions().getWarnMismatch();

  if (!checkMachine()) {
    auto DE = std::make_unique<DiagnosticEntry>(
        Diag::err_unrecognized_input_file,
        std::vector<std::string>{
            inputFile.getInput()->getResolvedPath().getNativePath(),
            config.getTargetOptions().getArch()});
    if (!WarnMismatch)
      config.raiseDiagEntry(std::move(DE));
    else
      return std::move(DE);
  }

  eld::Expected<bool> expCheckFlags = checkFlags();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expCheckFlags);
  if (!expCheckFlags.value())
    return false;

  if (!checkClass()) {
    auto DE = std::make_unique<DiagnosticEntry>(
        Diag::invalid_elf_class,
        std::vector<std::string>{inputFile.getInput()->decoratedPath(),
                                 config.getTargetOptions().getArch()});
    if (!WarnMismatch)
      config.raiseDiagEntry(std::move(DE));
    else
      return std::move(DE);
  }

  checkOSABI();

  return true;
}

template <class ELFT>
eld::Expected<uint32_t> ELFReader<ELFT>::computeShndx(const Elf_Sym &rawSym,
                                                      std::size_t idx) {
  ELFFileBase *EFileBase = llvm::cast<ELFFileBase>(&this->getSourceInput());
  uint32_t st_shndx = rawSym.st_shndx;
  // If the section should not be included, set the st_shndx to SHN_UNDEF
  // - A section in interrelated groups are not included.
  if (st_shndx < llvm::ELF::SHN_LORESERVE && st_shndx != llvm::ELF::SHN_UNDEF) {
    if (!EFileBase->getELFSection(st_shndx))
      st_shndx = llvm::ELF::SHN_UNDEF;
  }

  if (st_shndx == llvm::ELF::SHN_XINDEX) {
    eld::Expected<uint32_t> expShndx = getExtendedSymTabIdx(rawSym, idx);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expShndx);
    return expShndx.value();
  }
  return st_shndx;
}

template <class ELFT>
eld::Expected<llvm::StringRef> ELFReader<ELFT>::computeSymbolName(
    const Elf_Sym &rawSym, const ELFSection *S, llvm::StringRef stringTable,
    uint32_t st_shndx, ResolveInfo::Type ldType) const {
  if (ldType == ResolveInfo::Section) {
    if (!S)
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::idx_sect_not_found,
          {std::to_string(st_shndx),
           getSourceInput().getInput()->decoratedPath()}));
    return S->getName();
  } else {
    llvm::Expected<llvm::StringRef> expLdName = rawSym.getName(stringTable);
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(*this->getConfig().getDiagEngine(),
                                      expLdName);
    return expLdName.get();
  }
}

template <class ELFT>
eld::Expected<bool> ELFReader<ELFT>::verifySymbol(const LDSymbol *sym) {
  LinkerConfig &config = this->getConfig();
  if (!config.showZeroSizedSectionsWarnings() || !sym || !sym->hasFragRef() ||
      !sym->getSize())
    return true;
  const FragmentRef *fragRef = sym->getFragRef();
  const Fragment *frag = fragRef->getFragment();
  // Warn if fragment size is zero and the recorded symbol is non zero
  if (frag && !frag->getSize())
    config.raise(Diag::warning_zero_sized_fragment_for_non_zero_symbol)
        << frag->getOwningSection()->getName() << sym->getNameData()
        << sym->getResolveInfo()->getResolvedOrigin()->getInput()->getName();
  return true;
}

template <class ELFT>
void ELFReader<ELFT>::checkAndMayBeReportZeroSizedSection(
    const LDSymbol *sym) const {
  LinkerConfig &config = this->getConfig();
  if (!config.showZeroSizedSectionsWarnings() || !sym || !sym->hasFragRef() ||
      !sym->getSize())
    return;
  const FragmentRef *fragRef = sym->getFragRef();
  const Fragment *frag = fragRef->getFragment();
  // Warn if fragment size is zero and the recorded symbol is non zero
  if (frag && !frag->getSize())
    config.raise(Diag::warning_zero_sized_fragment_for_non_zero_symbol)
        << frag->getOwningSection()->getName() << sym->getNameData()
        << sym->getResolveInfo()->getResolvedOrigin()->getInput()->getName();
}

template <class ELFT>
eld::Expected<bool> ELFReader<ELFT>::readCompressedSection(ELFSection *S) {
  LinkerConfig &config = this->getConfig();

  config.raise(Diag::reading_compressed_section)
      << S->getName() << S->getOriginalInput()->getInput()->decoratedPath();
  if (!S->getSize())
    return true;
  llvm::StringRef rawData = S->getContents();

  if (rawData.size() < sizeof(typename ELFReader<ELFT>::Elf_Chdr))
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::err_cannot_read_section, {S->getName().str()}));

  const typename ELFReader<ELFT>::Elf_Chdr *hdr =
      reinterpret_cast<const typename ELFReader<ELFT>::Elf_Chdr *>(
          rawData.data());
  if (hdr->ch_type != llvm::ELF::ELFCOMPRESS_ZLIB)
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::err_cannot_read_section, {S->getName().str()}));

  size_t uncompressedSize = hdr->ch_size;
  typename ELFReader<ELFT>::uintX_t alignment =
      std::max<typename ELFReader<ELFT>::uintX_t>(hdr->ch_addralign, 1);
  rawData = rawData.slice(sizeof(*hdr), sizeof(*hdr) + uncompressedSize);

  char *uncompressedBuf = this->getModule().getUninitBuffer(uncompressedSize);
  if (llvm::Error e = llvm::compression::zlib::decompress(
          llvm::arrayRefFromStringRef(rawData), (uint8_t *)uncompressedBuf,
          uncompressedSize)) {
    plugin::DiagnosticEntry de =
        config.getDiagEngine()->convertToDiagEntry(std::move(e));
    return std::make_unique<plugin::DiagnosticEntry>(de);
  }

  // Reset the section flag, linker is going to write the data uncompressed
  S->setFlags(S->getFlags() & ~llvm::ELF::SHF_COMPRESSED);

  RegionFragment *frag =
      make<RegionFragment>(llvm::StringRef(uncompressedBuf, uncompressedSize),
                           S, Fragment::Type::Region, alignment);
  S->addFragment(frag);

  // Record stuff in the map file
  LayoutInfo *layoutInfo = this->getModule().getLayoutInfo();
  if (layoutInfo)
    layoutInfo->recordFragment(&this->getSourceInput(), S, frag);

  return true;
}

template <class ELFT>
eld::Expected<bool> ELFReader<ELFT>::readMergeStringSection(ELFSection *S) {
  LinkerConfig &config = this->getConfig();
  llvm::StringRef Contents = S->getContents();
  if (Contents.empty())
    return true;
  MergeStringFragment *F = make<MergeStringFragment>(S);
  if (!F->readStrings(config))
    return false;
  S->addFragment(F);
  LayoutInfo *layoutInfo = this->getModule().getLayoutInfo();
  if (layoutInfo)
    layoutInfo->recordFragment(&this->getSourceInput(), S, F);
  return true;
}

template class ELFReader<llvm::object::ELF32LE>;
template class ELFReader<llvm::object::ELF64LE>;
} // namespace eld
