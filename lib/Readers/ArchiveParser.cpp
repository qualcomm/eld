//===- ArchiveParser.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/ArchiveParser.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ArchiveFile.h"
#include "eld/Input/ArchiveMemberInput.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/PluginAPI/Expected.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm-c/Core.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/Binary.h"
#include "llvm/Object/ELFObjectFile.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Object/Error.h"
#include "llvm/Object/IRObjectFile.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Object/SymbolicFile.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/MemoryBufferRef.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/Path.h"
#include <cstdint>
#include <memory>
#include <optional>

using namespace eld;

inline eld::Expected<bool>
ArchiveParser::readSymbolTypesIfNeeded(ArchiveFile *archive,
                                       const ArchiveFile::Symbol &symbol,
                                       const ResolveInfo *info) const {
  if (!info || !info->isCommon() ||
      symbol.Type != ArchiveFile::Symbol::Uninitialized)
    return true;
  Input *member = archive->getLazyLoadMember(symbol.FileOffset);
  ASSERT(member, "Lazy load member must never be null!");
  return readSymbolTypesForMember(archive, member);
}

eld::Expected<uint32_t> ArchiveParser::parseFile(InputFile &inputFile) const {
  ArchiveFile *archiveFile = llvm::cast<ArchiveFile>(&inputFile);
  bool hasAFI = (archiveFile->getArchiveFileInfo() != nullptr);
  llvm::MemoryBufferRef memRef = inputFile.getInput()->getMemoryBufferRef();
  llvm::Expected<std::unique_ptr<llvm::object::Archive>> expArchiveReader =
      llvm::object::Archive::create(memRef);
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expArchiveReader);
  std::unique_ptr<llvm::object::Archive> archiveReader =
      std::move(*expArchiveReader);
  LinkerConfig &config = m_Module.getConfig();
  if (archiveReader->isEmpty()) {
    config.raise(Diag::note_empty_archive)
        << archiveFile->getInput()->decoratedPath();
    if (!hasAFI)
      archiveFile->initArchiveFileInfo();
    return 0;
  }
  if (archiveReader->isThin())
    archiveFile->setThinArchive();

  bool isWholeArchive =
      archiveFile->getInput()->getAttribute().isWholeArchive();

  if (isWholeArchive) {
    if (config.showWholeArchiveWarnings())
      config.raise(Diag::warn_whole_archive_enabled)
          << archiveFile->getInput()->decoratedPath();
    if (archiveFile->shouldSkipFile())
      return 0;
    archiveFile->setToSkip();
  }

  // Add members to the archive if they have not been added yet.
  auto initArchiveFile = [&](ArchiveFile *archiveFile) -> eld::Expected<bool> {
    if (hasAFI)
      return true;
    archiveFile->initArchiveFileInfo();
    if (m_Module.getPrinter()->isVerbose())
      config.raise(Diag::loading_all_members)
          << archiveFile->getInput()->decoratedPath();
    eld::Expected<bool> expAddMembers = addMembers(*archiveReader, archiveFile);
    if (!expAddMembers) {
      m_Module.setFailure(true);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expAddMembers);
    }
    if (config.showArchiveFileWarnings())
      warnRepeatedMembers(*archiveFile);
    return true;
  };

  if (isWholeArchive) {
    if (!hasAFI) {
      auto expInitAF = initArchiveFile(archiveFile);
      DG_ELDEXP_REPORT_AND_RETURN_FALSE_IF_ERROR(*config.getDiagEngine(),
                                                 expInitAF);
    }
    eld::Expected<uint32_t> expMemCount = includeAllMembers(archiveFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expMemCount);
    uint32_t numObjects = expMemCount.value();
    return numObjects;
  }

  if (!hasAFI) {
    auto expInitAF = initArchiveFile(archiveFile);
    DG_ELDEXP_REPORT_AND_RETURN_FALSE_IF_ERROR(*config.getDiagEngine(),
                                               expInitAF);
    eld::Expected<bool> expReadSymTab =
        readSymbolTable(*archiveReader, archiveFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSymTab);
    eld::Expected<bool> expSniff = sniffTargetAndWarnMembers(archiveFile);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expSniff);
    if (!expSniff.value())
      return 0;
  }

  // include the needed members in the archive and build up the input tree
  bool willSymResolved = false;
  InputFile *referredSite = nullptr;
  ObjectLinker &objLinker = *m_Module.getLinker()->getObjectLinker();
  LayoutInfo *layoutInfo = m_Module.getLayoutInfo();
  config.raise(Diag::verbose_performing_archive_symbol_resolution)
      << inputFile.getInput()->decoratedPath();
  do {
    willSymResolved = false;

    for (size_t idx = 0; idx < archiveFile->numOfSymbols(); ++idx) {
      // bypass if we already decided to include this symbol or not
      if (ArchiveFile::Symbol::Unknown != archiveFile->getSymbolStatus(idx))
        continue;

      // check if we should include this defined symbol
      ArchiveFile::Symbol &symbol = archiveFile->getSymbolTable()[idx];
      llvm::StringRef symbolName = archiveFile->getSymbolName(symbol);
      const ResolveInfo *info =
          m_Module.getNamePool().findInfo(symbolName.str());
      eld::Expected<bool> expReadTypes =
          readSymbolTypesIfNeeded(archiveFile, symbol, info);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadTypes);
      ArchiveFile::Symbol::SymbolStatus status =
          shouldIncludeSymbol(symbolName, info, symbol, &referredSite);
      if (ArchiveFile::Symbol::Include == status) {
        // include the object member from the given offset
        Input *I =
            archiveFile->getLazyLoadMember(archiveFile->getObjFileOffset(idx));
        if (!includeMember(I))
          continue;
        archiveFile->setSymbolStatus(idx, status);
        willSymResolved = true;
        if (referredSite) {
          llvm::StringRef SymName = archiveFile->getSymbolName(symbol);
          objLinker.recordArchiveMemberForReport(
              I, referredSite,
              llvm::cast<eld::ObjectFile>(I->getInputFile())
                  ->getSymbol(SymName.str()));
          if (layoutInfo) {
            layoutInfo->recordArchiveMember(
                I, referredSite, &symbol,
                llvm::cast<eld::ObjectFile>(I->getInputFile())
                    ->getSymbol(SymName.str()));
          }
        }
      } // end of if
    } // end of for
  } while (willSymResolved);

  return willSymResolved;
}

eld::Expected<bool>
ArchiveParser::readSymbolTable(const llvm::object::Archive &archiveReader,
                               ArchiveFile *archive) const {
  if (!archiveReader.hasSymbolTable()) {
    m_Module.setFailure(true);
    // An archive whose members are themselves archives has no symbols to
    // index, so suggesting ranlib is misleading. Report the nested member.
    for (Input *member : archive->getAllMembers()) {
      if (!member->getInputFile()->isArchive())
        continue;
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry{
          Diag::error_nested_archive_member,
          {archive->getInput()->decoratedPath(),
           llvm::cast<ArchiveMemberInput>(member)->getMemberName().str()}});
    }
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry{
        Diag::err_no_ar_symtab, {archive->getInput()->decoratedPath()}});
  }

  for (const llvm::object::Archive::Symbol &sym : archiveReader.symbols()) {
    llvm::Expected<llvm::object::Archive::Child> expMember = sym.getMember();
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expMember);
    const llvm::object::Archive::Child &member = expMember.get();
    archive->addSymbol(sym.getName(), member.getChildOffset(),
                       ArchiveFile::Symbol::Uninitialized);
  }
  return true;
}

eld::Expected<bool>
ArchiveParser::sniffTargetAndWarnMembers(ArchiveFile *archive) const {
  // Target sniffing and member warnings must not depend on COMMON resolution.
  LinkerConfig &config = m_Module.getConfig();
  for (Input *input : archive->getAllMembers()) {
    if (m_Module.isBackendInitialized()) {
      if (!config.showArchiveFileWarnings())
        break;
      if (input->getInputFile()->isObjectFile() ||
          input->getInputFile()->isBitcode())
        continue;
    }
    auto *member = llvm::cast<ArchiveMemberInput>(input);
    auto expBinaryObj = createMemberReader(*member);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expBinaryObj);
    const auto &binaryObj = expBinaryObj.value();
    if (!binaryObj) {
      if (config.showArchiveFileWarnings())
        config.raise(Diag::warn_unsupported_archive_member)
            << member->getMemberName() << archive->getInput()->decoratedPath();
      continue;
    }
    if (m_Module.isBackendInitialized())
      continue;

    uint16_t machine;
    bool is64Bit;
    if (auto *ELFObj =
            llvm::dyn_cast<llvm::object::ELFObjectFileBase>(binaryObj.get())) {
      if (!ELFObj->isLittleEndian())
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::fatal_big_endian_target,
                                    {archive->getInput()->decoratedPath()}));
      machine = ELFObj->getEMachine();
      is64Bit = ELFObj->is64Bit();
    } else if (auto *IRObj = llvm::dyn_cast<llvm::object::IRObjectFile>(
                   binaryObj.get())) {
      llvm::Triple triple(IRObj->getTargetTriple());
      if (!triple.isLittleEndian())
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::fatal_big_endian_target,
                                    {archive->getInput()->decoratedPath()}));
      machine = llvm::ELF::convertTripleArchTypeToEMachine(triple.getArch());
      is64Bit = triple.isArch64Bit();
    } else {
      continue;
    }
    if (!m_Module.getLinker()->initializeTarget(machine, is64Bit))
      return false;
  }
  return true;
}

eld::Expected<bool>
ArchiveParser::readSymbolTypesForMember(ArchiveFile *archive,
                                        Input *memberInput) const {
  ArchiveMemberInput *member = llvm::cast<ArchiveMemberInput>(memberInput);
  uint64_t memberOffset = member->getChildOffset();
  ArchiveSymbolInfoTable symbolInfoTable;

  for (const ArchiveFile::Symbol &symbol : archive->getSymbolTable()) {
    if (symbol.FileOffset == memberOffset)
      symbolInfoTable[{memberOffset, archive->getSymbolName(symbol)}] =
          ArchiveFile::Symbol::NoType;
  }

  eld::Expected<bool> expComputeResult =
      computeSymInfoTableForMember(*member, symbolInfoTable);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expComputeResult);

  // TODO: Perhaps it can be parallellized/improved.
  for (ArchiveFile::Symbol &symbol : archive->getSymbolTable()) {
    if (symbol.FileOffset != memberOffset)
      continue;
    auto symIt =
        symbolInfoTable.find({memberOffset, archive->getSymbolName(symbol)});
    ASSERT(symIt != symbolInfoTable.end(),
           "Missing required symbol information!");
    symbol.Type = symIt->second;
  }
  return true;
}

eld::Expected<bool> ArchiveParser::computeSymInfoTableForMember(
    const ArchiveMemberInput &member,
    ArchiveSymbolInfoTable &symbolInfoTable) const {

  eld::Expected<std::unique_ptr<llvm::object::Binary>> expBinaryObj =
      createMemberReader(member);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expBinaryObj);

  std::unique_ptr<llvm::object::Binary> binaryObj =
      std::move(expBinaryObj.value());

  // Return true if member is not a binary object.
  // Note: it is not an error if a member is of unsupported type.
  if (!binaryObj)
    return true;

  if (binaryObj->isELF()) {
    ASSERT(llvm::cast<llvm::object::ELFObjectFileBase>(binaryObj.get())
               ->isRelocatableObject(),
           "Only relocatable object files are supported as archive members!");
    if (auto ELFObjFile =
            llvm::dyn_cast<llvm::object::ELFObjectFile<llvm::object::ELF32LE>>(
                binaryObj.get())) {
      eld::Expected<bool> expComputeResult = computeSymInfoTableForELFMember(
          *ELFObjFile, member.getChildOffset(), symbolInfoTable);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expComputeResult);
    } else if (auto ELFObjFile = llvm::dyn_cast<
                   llvm::object::ELFObjectFile<llvm::object::ELF64LE>>(
                   binaryObj.get())) {
      eld::Expected<bool> expComputeResult = computeSymInfoTableForELFMember(
          *ELFObjFile, member.getChildOffset(), symbolInfoTable);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expComputeResult);
    } else {
      std::string message =
          binaryObj->getFileName().str() + " has unsupported ELF type!";
      llvm_unreachable(message.c_str());
    }
  } else if (auto IRObj =
                 llvm::dyn_cast<llvm::object::IRObjectFile>(binaryObj.get())) {
    eld::Expected<bool> expComputeResult = computeSymInfoTableForIRMember(
        *IRObj, member.getChildOffset(), symbolInfoTable);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expComputeResult);
  } else {
    std::string message =
        binaryObj->getFileName().str() + " has unsupported type!";
    llvm_unreachable(message.c_str());
  }
  return true;
}

template <class ELFT>
eld::Expected<bool> ArchiveParser::computeSymInfoTableForELFMember(
    const llvm::object::ELFObjectFile<ELFT> &ELFObjFile, uint64_t memberOffset,
    ArchiveSymbolInfoTable &symbolInfoTable) const {
  ASSERT(ELFObjFile.isRelocatableObject(),
         "Only relocatable object files are supported as archive members!");
  using Elf_Sym = typename ELFT::Sym;

  for (const llvm::object::ELFSymbolRef &sym : ELFObjFile.symbols()) {
    llvm::Expected<const Elf_Sym *> expRawSym =
        ELFObjFile.getSymbol(sym.getRawDataRefImpl());
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expRawSym);
    const Elf_Sym *rawSym = expRawSym.get();
    if (rawSym->getBinding() != llvm::ELF::STB_LOCAL &&
        rawSym->st_shndx != llvm::ELF::SHN_UNDEF) {
      llvm::Expected<llvm::StringRef> expName = sym.getName();
      LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expName);
      llvm::StringRef name = expName.get();

      llvm::Expected<llvm::object::SymbolRef::Type> expRefType = sym.getType();
      LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expRefType);
      llvm::object::SymbolRef::Type reftype = expRefType.get();

      auto iter = symbolInfoTable.find({memberOffset, name});
      if (iter == symbolInfoTable.end())
        continue;

      GNULDBackend &backend = m_Module.getBackend();
      ArchiveFile::Symbol::SymbolType &type = iter->second;
      type = ArchiveFile::Symbol::NoType;
      if (rawSym->getBinding() == llvm::ELF::STB_WEAK) {
        type = ArchiveFile::Symbol::Weak;
      } else if (rawSym->st_shndx < llvm::ELF::SHN_LOPROC) {
        if (reftype == llvm::object::SymbolRef::ST_Data)
          type = ArchiveFile::Symbol::DefineData;
        else if (reftype == llvm::object::SymbolRef::ST_Function)
          type = ArchiveFile::Symbol::DefineFunction;
      } else if (rawSym->st_shndx == ResolveInfo::Common ||
                 backend.getSymDesc(rawSym->st_shndx) == ResolveInfo::Common) {
        type = ArchiveFile::Symbol::Common;
      }
    }
  }
  return true;
}

eld::Expected<bool> ArchiveParser::computeSymInfoTableForIRMember(
    const llvm::object::IRObjectFile &IRObj, uint64_t memberOffset,
    ArchiveSymbolInfoTable &symbolInfoTable) const {
  LinkerConfig &config = m_Module.getConfig();

  for (const llvm::object::BasicSymbolRef &sym : IRObj.symbols()) {
    // FIXME: Should we use auto for LLVM APIs?
    // Because if an LLVM API changes, the return type from
    // llvm::Expected<uint32_t> to llvm::Expected<uint64_t> then
    // the code may become incorrect without us knowing.
    llvm::Expected<uint32_t> expFlags = sym.getFlags();
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expFlags);
    uint32_t flags = expFlags.get();

    std::string name;
    llvm::raw_string_ostream nameOS(name);
    llvm::Error err = sym.printName(nameOS);
    if (err)
      return std::make_unique<plugin::DiagnosticEntry>(
          config.getDiagEngine()->convertToDiagEntry(std::move(err)));
    nameOS.flush();

    auto it = symbolInfoTable.find({memberOffset, name});
    if (it == symbolInfoTable.end())
      continue;
    ArchiveFile::Symbol::SymbolType &type = it->second;
    if (flags & llvm::object::SymbolRef::SF_Common) {
      type = ArchiveFile::Symbol::Common;
    } else if (flags & llvm::object::SymbolRef::SF_Weak) {
      type = ArchiveFile::Symbol::Weak;
    } else if (flags & llvm::object::SymbolRef::SF_Global) {
      if (flags & llvm::object::SymbolRef::SF_Executable)
        type = ArchiveFile::Symbol::DefineFunction;
      else
        type = ArchiveFile::Symbol::DefineData;
    }
  }
  return true;
}

eld::Expected<bool>
ArchiveParser::addMembers(llvm::object::Archive &archiveReader,
                          ArchiveFile *archive) const {
  LinkerConfig &config = m_Module.getConfig();
  llvm::Error err = llvm::Error::success();
  for (const llvm::object::Archive::Child &member :
       archiveReader.children(err, /*SkipInternal=*/true)) {
    eld::Expected<Input *> expInput =
        createMemberInput(archiveReader, member, archive);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expInput);
    Input *I = expInput.value();
    archive->addLazyLoadMember(member.getChildOffset(), I);
    archive->addMember(I);
    config.raise(Diag::loading_member) << I->decoratedPath();
  }
  if (err)
    return std::make_unique<plugin::DiagnosticEntry>(
        config.getDiagEngine()->convertToDiagEntry(std::move(err)));
  return true;
}

// GNU ar can add the members of a regular archive to a thin archive without
// copying them out. Such a member is named "/N:M", where N is the offset of the
// regular archive's path in the string table and M is the offset of the member
// header inside that regular archive. Returns the path and the offset, or
// std::nullopt if the member is not such a reference.
static std::optional<std::pair<llvm::StringRef, uint64_t>>
parseNestedThinMemberName(const llvm::object::Archive &archiveReader,
                          const llvm::object::Archive::Child &member) {
  if (!archiveReader.isThin())
    return std::nullopt;
  llvm::Expected<llvm::StringRef> expRawName = member.getRawName();
  if (!expRawName) {
    llvm::consumeError(expRawName.takeError());
    return std::nullopt;
  }
  llvm::StringRef rawName = expRawName->rtrim(' ');
  if (!rawName.consume_front("/"))
    return std::nullopt;
  auto [strTabOffsetStr, memberOffsetStr] = rawName.split(':');
  uint64_t strTabOffset = 0, memberOffset = 0;
  if (memberOffsetStr.empty() ||
      strTabOffsetStr.getAsInteger(10, strTabOffset) ||
      memberOffsetStr.getAsInteger(10, memberOffset))
    return std::nullopt;
  llvm::StringRef strTab = archiveReader.getStringTable();
  if (strTabOffset >= strTab.size())
    return std::nullopt;
  // GNU string table entries end with "/\n".
  llvm::StringRef path = strTab.substr(strTabOffset);
  path = path.substr(0, path.find('\n'));
  path.consume_back("/");
  if (path.empty())
    return std::nullopt;
  return std::make_pair(path, memberOffset);
}

eld::Expected<std::pair<std::string, MemoryArea *>>
ArchiveParser::getNestedThinMemberData(const ArchiveFile &archiveFile,
                                       llvm::object::Archive &archiveReader,
                                       llvm::StringRef nestedArchiveName,
                                       uint64_t memberOffset) const {
  LinkerConfig &config = m_Module.getConfig();
  // Like other thin archive members, the path is relative to the thin archive.
  llvm::SmallString<256> nestedPath;
  if (!llvm::sys::path::is_absolute(nestedArchiveName))
    nestedPath = llvm::sys::path::parent_path(
        archiveReader.getMemoryBufferRef().getBufferIdentifier());
  llvm::sys::path::append(nestedPath, nestedArchiveName);
  std::string archivePath = archiveFile.getInput()->decoratedPath();
  auto readError = [&](llvm::StringRef memberName) {
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::error_failed_to_read_thin_archive_mem,
        std::vector<std::string>{archivePath, memberName.str(),
                                 nestedPath.str().str()});
  };

  // Several members usually point into the same archive, so read it once.
  MemoryArea *&nestedData = m_NestedThinArchives[nestedPath.str()];
  if (!nestedData) {
    MemoryArea *data = make<MemoryArea>(nestedPath.str());
    if (!data->Init(config.getDiagEngine()))
      return readError(nestedArchiveName);
    nestedData = data;
  }

  llvm::Expected<std::unique_ptr<llvm::object::Archive>> expNested =
      llvm::object::Archive::create(nestedData->getMemoryBufferRef());
  if (!expNested) {
    llvm::consumeError(expNested.takeError());
    return readError(nestedArchiveName);
  }
  llvm::object::Archive &nested = **expNested;
  // A member of a thin archive would be read into a buffer owned by the
  // temporary reader above, so only regular archives are supported here.
  llvm::StringRef contents = nestedData->getContents();
  if (nested.isThin() || memberOffset >= contents.size())
    return readError(nestedArchiveName);

  llvm::Error err = llvm::Error::success();
  llvm::object::Archive::Child child(&nested, contents.data() + memberOffset,
                                     &err);
  if (err)
    return std::make_unique<plugin::DiagnosticEntry>(
        config.getDiagEngine()->convertToDiagEntry(std::move(err)));
  // The reader checks only that the header fits, so check that the member
  // data also lies inside the regular archive before anything reads it.
  llvm::Expected<uint64_t> expSize = child.getSize();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expSize);
  uint64_t dataOffset = child.getDataOffset();
  if (dataOffset > contents.size() || *expSize > contents.size() - dataOffset)
    return readError(nestedArchiveName);
  llvm::Expected<llvm::StringRef> expName = child.getName();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expName);
  llvm::Expected<llvm::MemoryBufferRef> expBuf = child.getMemoryBufferRef();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expBuf);
  return std::make_pair(expName->str(), make<MemoryArea>(*expBuf));
}

eld::Expected<Input *>
ArchiveParser::createMemberInput(llvm::object::Archive &archiveReader,
                                 const llvm::object::Archive::Child &member,
                                 ArchiveFile *archive) const {
  if (auto nestedRef = parseNestedThinMemberName(archiveReader, member)) {
    auto expNested = getNestedThinMemberData(
        *archive, archiveReader, nestedRef->first, nestedRef->second);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expNested);
    auto &[nestedMemName, nestedMemData] = expNested.value();
    Input *memberInput = archive->createMemberInput(
        nestedMemName, nestedMemData, member.getChildOffset());
    if (!memberInput)
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry{
          Diag::error_create_archive_member_input,
          {nestedMemName, archive->getInput()->decoratedPath()}});
    return memberInput;
  }

  llvm::Expected<llvm::StringRef> expMemName = member.getName();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expMemName);
  llvm::StringRef memName = expMemName.get();

  eld::Expected<MemoryArea *> expMemberData =
      getMemberData(*archive, archiveReader, member);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expMemberData);
  MemoryArea *memberData = expMemberData.value();

  Input *memberInput =
      archive->createMemberInput(memName, memberData, member.getChildOffset());

  if (!memberInput) {
    std::string archiveName = archive->getInput()->decoratedPath();
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry{
        Diag::error_create_archive_member_input, {memName.str(), archiveName}});
  }

  return memberInput;
}

eld::Expected<uint32_t>
ArchiveParser::includeAllMembers(ArchiveFile *archive) const {
  ObjectLinker &objLinker = *m_Module.getLinker()->getObjectLinker();
  LayoutInfo *layoutInfo = m_Module.getLayoutInfo();
  uint32_t IncludeMemberCount = 0;
  for (Input *member : archive->getAllMembers()) {
    objLinker.recordWholeArchiveMemberForReport(member);
    if (layoutInfo)
      layoutInfo->recordWholeArchiveMember(member);
    if (includeMember(member))
      ++IncludeMemberCount;
  }
  return IncludeMemberCount;
}

eld::Expected<bool> ArchiveParser::includeMember(Input *member) const {
  bool isPostLTOPhase = m_Module.isPostLTOPhase();
  ObjectLinker &objLinker = *m_Module.getLinker()->getObjectLinker();
  if (member->getInputFile()->getKind() == InputFile::BitcodeFileKind &&
      isPostLTOPhase)
    return false;
  if (!objLinker.readAndProcessInput(member, isPostLTOPhase))
    return false;
  static_cast<ArchiveMemberInput *>(member)
      ->getArchiveFile()
      ->incrementLoadedMemberCount();
  return true;
}

ArchiveFile::Symbol::SymbolStatus ArchiveParser::shouldIncludeSymbol(
    llvm::StringRef SymName, const ResolveInfo *info,
    const ArchiveFile::Symbol &S, InputFile **F) const {
  bool isPostLTOPhase = m_Module.isPostLTOPhase();
  // TODO: handle symbol version issue and user defined symbols
  LayoutInfo *layoutInfo = m_Module.getLayoutInfo();

  if (!info)
    return ArchiveFile::Symbol::Unknown;

  if (!info->isUndef()) {
    if (info->isCommon() && definedSameType(info, S.Type)) {
      if (layoutInfo) {
        InputFile *oldInput = info->resolvedOrigin();
        if (oldInput) {
          *F = oldInput;
        }
      }
      return ArchiveFile::Symbol::Include;
    }
    return ArchiveFile::Symbol::Exclude;
  }

  if (info->isWeak())
    return ArchiveFile::Symbol::Unknown;
  if (layoutInfo) {
    InputFile *oldInput = info->resolvedOrigin();
    if (oldInput) {
      *F = oldInput;
    }
  }

  // Dont use a vector to lookup, as the lookup may prove costly.
  // The number of symbols in the extern list is very less, so adding a map
  // doesnot hurt performance.
  if (m_Module.hasSymbolInNeededSet(SymName))
    return ArchiveFile::Symbol::Include;

  // If a Bitcode file has a reference to the wrap symbol, then lets use the
  // behavior below, since postLTOPhase may start pulling the symbol from
  // Archive libraries.
  if (isPostLTOPhase && !m_Module.hasWrapReference(SymName))
    return ArchiveFile::Symbol::Include;

  // If there is no wrap option specified we default to the behavior (or
  // If there is no wrap option set for this symbol, lets use the default
  // behavior
  if (m_Module.getConfig().options().renameMap().empty() ||
      !m_Module.getConfig().options().renameMap().count(SymName))
    return ArchiveFile::Symbol::Include;

  // If there is a wrap option specified for that symbol, we only pull from
  // an archive, if the real symbol is still undefined.
  std::string realSymbol = ("__real_" + SymName).str();
  ResolveInfo *RealSymbol = m_Module.getNamePool().findInfo(realSymbol);
  if (RealSymbol && RealSymbol->isUndef())
    return ArchiveFile::Symbol::Include;

  return ArchiveFile::Symbol::Exclude;
}

bool ArchiveParser::definedSameType(
    const ResolveInfo *info, ArchiveFile::Symbol::SymbolType type) const {
  if (type == ArchiveFile::Symbol::DefineData &&
      info->type() == ResolveInfo::Object)
    return true;
  if (type == ArchiveFile::Symbol::DefineFunction &&
      info->type() == ResolveInfo::Function)
    return true;
  return false;
}

eld::Expected<std::unique_ptr<llvm::object::Binary>>
ArchiveParser::createMemberReader(const ArchiveMemberInput &member) const {
  llvm::LLVMContext &context = *llvm::unwrap(llvm::getGlobalContextForCAPI());
  llvm::Expected<std::unique_ptr<llvm::object::Binary>> expBinaryObj =
      llvm::object::createBinary(member.getMemoryBufferRef(), &context);
  DiagnosticEngine &diagEngine = *m_Module.getConfig().getDiagEngine();

  if (expBinaryObj)
    return std::move(expBinaryObj.get());

  llvm::Error E = expBinaryObj.takeError();
  llvm::Error newE = llvm::handleErrors(
      std::move(E),
      [&](std::unique_ptr<llvm::ErrorInfoBase> EIB) -> llvm::Error {
        if (EIB->convertToErrorCode() !=
            llvm::object::object_error::invalid_file_type)
          return std::move(EIB);
        return llvm::Error::success();
      });
  if (newE)
    return std::make_unique<plugin::DiagnosticEntry>(
        diagEngine.convertToDiagEntry(std::move(newE)));

  return std::unique_ptr<llvm::object::Binary>(nullptr);
}

eld::Expected<MemoryArea *>
ArchiveParser::getMemberData(const ArchiveFile &archiveFile,
                             llvm::object::Archive &archiveReader,
                             const llvm::object::Archive::Child &member) const {
  LinkerConfig &config = m_Module.getConfig();
  llvm::Expected<llvm::StringRef> expMemName = member.getName();
  LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expMemName);
  llvm::StringRef memName = expMemName.get();
  MemoryArea *memberData = nullptr;
  if (!archiveFile.isThin() || !config.options().hasMappingFile()) {
    llvm::Expected<llvm::MemoryBufferRef> expMemberDataRef =
        member.getMemoryBufferRef();
    LLVMEXP_RETURN_DIAGENTRY_IF_ERROR(expMemberDataRef);
    llvm::MemoryBufferRef memberDataRef = expMemberDataRef.get();

    // Take ownership of thin archive buffers.
    // Thin member buffers are deleted when archiveReader is destroyed.
    if (archiveReader.isThin()) {
      // Currently, the flow of thin buffers allocation/deallocation is weird in
      // llvm archive. A new buffer is created each time
      // llvm::object::Archive::Child::getBuffer is called for a thin archive
      // member. We don't care about thin buffers other than the latest one,
      // and thus they can safely be (automatically) deleted once the if-scope
      // ends.
      std::vector<std::unique_ptr<llvm::MemoryBuffer>> thinBuffers =
          archiveReader.takeThinBuffers();
      memberData = eld::make<MemoryArea>(std::move(thinBuffers.back()));
    } else {
      memberData = eld::make<MemoryArea>(memberDataRef);
    }
  } else {
    std::string memberPath = config.getMappedThinArchiveMember(
        archiveFile.getInput()->decoratedPath(/*showAbsolute=*/false),
        memName.str());
    memberData = make<MemoryArea>(memberPath);
    if (!memberData->Init(config.getDiagEngine())) {
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::error_failed_to_read_thin_archive_mem,
          std::vector<std::string>{archiveFile.getInput()->decoratedPath(),
                                   memName.str(), memberPath});
    }
  }
  return memberData;
}

void ArchiveParser::warnRepeatedMembers(const ArchiveFile &archiveFile) const {
  LinkerConfig &config = m_Module.getConfig();
  std::unordered_map<uint64_t, size_t> memDataHashToMemIdxMap;
  const std::vector<Input *> &archiveMembers = archiveFile.getAllMembers();
  std::vector<uint64_t> archiveMemberHashes(archiveMembers.size(), 0);
  size_t useThreads = config.useThreads();
  eld::plugin::ThreadPool *Pool = m_Module.getThreadPool();
  auto computeAndSetHash = [&](size_t i) {
    archiveMemberHashes[i] =
        llvm::hash_value(archiveMembers[i]->getFileContents());
  };
  for (size_t i = 0; i < archiveMembers.size(); ++i) {
    if (useThreads)
      Pool->run(computeAndSetHash, i);
    else
      computeAndSetHash(i);
  }
  if (useThreads) {
    Pool->wait();
  }
  for (size_t i = 0; i < archiveMembers.size(); ++i) {
    const ArchiveMemberInput *member =
        llvm::cast<ArchiveMemberInput>(archiveMembers[i]);
    uint64_t hash = archiveMemberHashes[i];
    auto iter = memDataHashToMemIdxMap.find(hash);
    if (iter != memDataHashToMemIdxMap.end()) {
      size_t prevMemIdx = iter->second;
      const ArchiveMemberInput *prevMember =
          llvm::cast<ArchiveMemberInput>(archiveMembers[prevMemIdx]);
      config.raise(Diag::warn_archive_mem_repeated_content)
          << archiveFile.getInput()->decoratedPath() << member->getMemberName()
          << i << prevMember->getMemberName() << prevMemIdx;
    } else {
      memDataHashToMemIdxMap[hash] = i;
    }
  }
}
