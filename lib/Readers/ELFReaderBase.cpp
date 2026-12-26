//===- ELFReaderBase.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/ELFReaderBase.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ObjectFile.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/Readers/DynamicELFReader.h"
#include "eld/Readers/ELFReader.h"
#include "eld/Readers/ExecELFReader.h"
#include "eld/Readers/RelocELFReader.h"
#include "llvm/Support/ErrorHandling.h"
#include <type_traits>

using namespace eld;

ELFReaderBase::ELFReaderBase(LinkerConfig &Config, Module &LinkModule,
                             InputFile &Source)
    : LinkConfig(Config), LinkModule(LinkModule), SourceInput(Source) {}

eld::Expected<std::unique_ptr<ELFReaderBase>>
ELFReaderBase::Create(LinkerConfig &Config, Module &Module,
                      InputFile &InputFile) {
  plugin::DiagnosticEntry diagEntry;
  std::unique_ptr<ELFReaderBase> reader;

  eld::Expected<ObjectFile::ELFKind> fileKind =
      ELFReaderBase::inspectELFKind(InputFile);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(fileKind);

  // Set the ELF kind in the object file
  llvm::dyn_cast<ObjectFile>(&InputFile)->setELFKind(*fileKind);

  if ((*fileKind == ObjectFile::ELFKind::ELF32BEKind) ||
      (*fileKind == ObjectFile::ELFKind::ELF64BEKind))
    return std::make_unique<plugin::DiagnosticEntry>(
        plugin::DiagnosticEntry(Diag::fatal_big_endian_target,
                                {InputFile.getInput()->decoratedPath()}));

  if (*fileKind == ObjectFile::ELFKind::ELF32LEKind)
    return createImpl<llvm::object::ELF32LE>(Config, Module, InputFile);
  else if (*fileKind == ObjectFile::ELFKind::ELF64LEKind)
    return createImpl<llvm::object::ELF64LE>(Config, Module, InputFile);
  return {};
}

template <class ELFT>
eld::Expected<std::unique_ptr<ELFReaderBase>>
ELFReaderBase::createImpl(LinkerConfig &Config, Module &module,
                          InputFile &inputFile) {
  if (inputFile.isObjectFile()) {
    auto expReader = RelocELFReader<ELFT>::Create(Config, module, inputFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);
    return std::move(expReader.value());
  }

  if (inputFile.isDynamicLibrary()) {
    auto expReader = DynamicELFReader<ELFT>::Create(Config, module, inputFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);
    return std::move(expReader.value());
  }

  if (inputFile.isExecutableELFFile()) {
    auto expReader = ExecELFReader<ELFT>::Create(Config, module, inputFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);
    return std::move(expReader.value());
  }

  llvm_unreachable("Unsupported ELF object type!");
}

void ELFReaderBase::setSymbolsAliasInfo() {
  ASSERT(0,
         "setSymbolsAliasInfo must only be called for dynamic object files.");
}

ResolveInfo::Type ELFReaderBase::getSymbolType(uint8_t Info, uint32_t Shndx) {
  ResolveInfo::Type result = static_cast<ResolveInfo::Type>(Info & 0xF);
  if (Shndx == llvm::ELF::SHN_ABS && result == ResolveInfo::Section) {
    return ResolveInfo::Object;
  }
  return result;
}

ResolveInfo::Desc ELFReaderBase::getSymbolDesc(const GNULDBackend &Backend,
                                               uint32_t Shndx, uint8_t Binding,
                                               InputFile &InputFile,
                                               bool IsOrdinary) {
  if (IsOrdinary) {
    if (Shndx == llvm::ELF::SHN_UNDEF)
      return ResolveInfo::Undefined;

    if (Shndx == llvm::ELF::SHN_ABS)
      return ResolveInfo::Define;

    if (Shndx == llvm::ELF::SHN_COMMON)
      return ResolveInfo::Common;

    if (Shndx >= llvm::ELF::SHN_LOPROC && Shndx <= llvm::ELF::SHN_HIPROC) {
      ResolveInfo::Desc desc = Backend.getSymDesc(Shndx);
      if (desc != ResolveInfo::NoneDesc)
        return desc;
    }
  }

  ELFFileBase *ObjFile = llvm::dyn_cast<ELFFileBase>(&InputFile);
  // an ELF symbol defined in a section which we are not including
  // must be treated as undefined.
  if (nullptr == ObjFile->getELFSection(Shndx) ||
      (Binding != llvm::ELF::STB_LOCAL &&
       (ObjFile->getELFSection(Shndx)->isIgnore() ||
        ObjFile->getELFSection(Shndx)->isDiscard()))) {
    return ResolveInfo::Undefined;
  }

  return ResolveInfo::Define;
}

ResolveInfo::Binding ELFReaderBase::getSymbolBinding(uint8_t Binding,
                                                     uint32_t Shndx,
                                                     ELFFileBase &EFileBase) {
  switch (Binding) {
  case llvm::ELF::STB_LOCAL:
    return ResolveInfo::Local;
  case llvm::ELF::STB_GLOBAL: {
    ELFSection *S = EFileBase.getELFSection(Shndx);
    // If we have a section by that section index, the symbol is not really an
    // absolute symbol. Its still associated as a GLOBAL symbol by what the
    // object file contained binding was.
    if (S && !S->isIgnore() && !S->isDiscard())
      return ResolveInfo::Global;
    if (Shndx == llvm::ELF::SHN_ABS)
      return ResolveInfo::Absolute;
    return ResolveInfo::Global;
  }
  case llvm::ELF::STB_WEAK:
    return ResolveInfo::Weak;
  }

  return ResolveInfo::NoneBinding;
}

eld::Expected<ResolveInfo *>
ELFReaderBase::computeGroupSignature(const ELFSection *S) const {
  ASSERT(0, "setPostLTOCommonSymbolsOrigin must only be called for relocatable "
            "object files.");
  return static_cast<ResolveInfo *>(nullptr);
}

eld::Expected<std::vector<uint32_t>>
ELFReaderBase::getGroupMemberIndices(const ELFSection *S) const {
  ASSERT(0, "getGroupMemberIndices must only be called for relocatable "
            "object files.");
  return {};
}

eld::Expected<uint32_t> ELFReaderBase::getGroupFlag(const ELFSection *S) const {
  ASSERT(0, "getGroupFlag must only be called for relocatable "
            "object files.");
  return {};
}

eld::Expected<bool> ELFReaderBase::readCompressedSection(ELFSection *S) {
  ASSERT(0, "readCompressedSection must only be called for relocatable "
            "object files.");
  return false;
}

eld::Expected<bool> ELFReaderBase::readMergeStringSection(ELFSection *S) {
  ASSERT(0, "readMergeStringSection must only be called for relocatable "
            "object files.");
  return false;
}

void ELFReaderBase::setPostLTOCommonSymbolsOrigin() const {
  ASSERT(0, "setPostLTOCommonSymbolsOrigin must only be called for relocatable "
            "object files.");
}

eld::Expected<bool> ELFReaderBase::readOneGroup(ELFSection *S) {
  ASSERT(0, "readOneGroup must only be called for relocatable "
            "object files.");
  return false;
}

eld::Expected<bool> ELFReaderBase::readRelocationSection(ELFSection *RS) {
  ASSERT(0, "readRelocationSection must only be called for relocatable "
            "object files.");
  return false;
}

eld::Expected<ObjectFile::ELFKind>
ELFReaderBase::inspectELFKind(const InputFile &I) {
  unsigned char size;
  unsigned char endian;

  llvm::MemoryBufferRef MB(I.getInput()->getMemoryBufferRef());

  std::tie(size, endian) = llvm::object::getElfArchType(MB.getBuffer());

  auto reportDiag = [&](llvm::StringRef Msg) {
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::corrupt_input_file,
        {I.getInput()->decoratedPath(), std::string(Msg)}));
  };

  if (endian != llvm::ELF::ELFDATA2LSB && endian != llvm::ELF::ELFDATA2MSB)
    return reportDiag("corrupted ELF file: invalid data encoding");
  if (size != llvm::ELF::ELFCLASS32 && size != llvm::ELF::ELFCLASS64)
    return reportDiag("corrupted ELF file: invalid file class");

  size_t bufSize = MB.getBuffer().size();
  if ((size == llvm::ELF::ELFCLASS32 &&
       bufSize < sizeof(llvm::ELF::Elf32_Ehdr)) ||
      (size == llvm::ELF::ELFCLASS64 &&
       bufSize < sizeof(llvm::ELF::Elf64_Ehdr)))
    return reportDiag("corrupted ELF file: file is too short");

  if (size == llvm::ELF::ELFCLASS32)
    return (endian == llvm::ELF::ELFDATA2LSB)
               ? ObjectFile::ELFKind::ELF32LEKind
               : ObjectFile::ELFKind::ELF32BEKind;
  return (endian == llvm::ELF::ELFDATA2LSB) ? ObjectFile::ELFKind::ELF64LEKind
                                            : ObjectFile::ELFKind::ELF64BEKind;
}

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
// FIXME: Move ELFRelocObjParser::readSections to RelocELFReader::readSections
eld::Expected<void> ELFReaderBase::readSections() {
  ASSERT(0, "readSections must only be called for shared object files.");
  return {};
}
#endif
