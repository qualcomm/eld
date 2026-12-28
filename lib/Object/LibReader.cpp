//===- LibReader.cpp-------------------------------------------------------===//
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

#include "eld/Object/LibReader.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/Input/InputTree.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/OutputTarWriter.h"
#include "eld/Support/RegisterTimer.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/ArchiveWriter.h"

using namespace eld;

LibReader::LibReader(Module &LinkModule, ObjectLinker *ObjLinker)
    : LinkModule(LinkModule), ObjLinker(ObjLinker) {}

LibReader::~LibReader() = default;

static std::string getStartLibArchiveName(bool IsThin, uint64_t Id) {
  llvm::StringRef Prefix = IsThin ? "<start-lib-thin:" : "<start-lib:";
  return (llvm::Twine(Prefix) + llvm::Twine(Id) + ">").str();
}

bool LibReader::readLib(InputBuilder::InputIteratorT &CurrentNode,
                        LinkerConfig &Config, bool IsPostLTOPhase) {
  LayoutInfo *Layout = LinkModule.getLayoutInfo();
  Attribute LibAttributes;
  bool IsThin = false;
  uint64_t LibId = 0;
  bool ReuseArchiveOnly = false;
  MemoryArea *CachedArchiveArea = nullptr;

  if (Layout)
    Layout->recordInputActions(LayoutInfo::StartLib, nullptr);

  std::vector<llvm::NewArchiveMember> Members;
  llvm::SmallVector<std::string, 0> MemberNames;

  // Build archive members from the in-between inputs.
  while ((*CurrentNode)->getKind() != Node::LibEnd) {
    if (const auto *Start = llvm::dyn_cast<LibStart>(*CurrentNode)) {
      LibAttributes = Start->getAttribute();
      IsThin = Start->isThin();
      LibId = Start->getId();
      if (IsPostLTOPhase) {
        std::string ArchiveName = getStartLibArchiveName(IsThin, LibId);
        CachedArchiveArea =
            Input::getMemoryAreaForPath(ArchiveName, Config.getDiagEngine());
        if (CachedArchiveArea)
          ReuseArchiveOnly = true;
      }
      ++CurrentNode;
      continue;
    }

    FileNode *InputNode = llvm::dyn_cast<FileNode>(*CurrentNode);
    if (!InputNode) {
      ++CurrentNode;
      continue;
    }

    if (ReuseArchiveOnly) {
      ++CurrentNode;
      continue;
    }

    Input *MemberInput = InputNode->getInput();
    if (!MemberInput->resolvePath(Config))
      return false;

    // The synthetic archive below is what the linker processes, but the
    // response file still names the original inputs between --start-lib and
    // --end-lib.  Capture those inputs explicitly for --reproduce; unlike a
    // normal archive, the synthetic archive has no on-disk parent archive
    // from which the reproducer can recover them.
    if (auto *TarWriter = LinkModule.getOutputTarWriter()) {
      InputFile *MemberFile = MemberInput->getInputFile();
      if (!MemberFile) {
        MemberFile = InputFile::create(MemberInput, Config.getDiagEngine());
        if (!MemberFile)
          return false;
        MemberInput->setInputFile(MemberFile);
      }
      MappingFile::Kind Kind = MemberFile->isBitcode()
                                   ? MappingFile::Kind::Bitcode
                                   : MappingFile::Kind::ObjectFile;
      MemberFile->setMappedPath(MemberInput->getName());
      MemberFile->setMappingFileKind(Kind);
      TarWriter->addInputFile(MemberFile, /*isLTOObject=*/false);
    }

    if (IsThin)
      MemberNames.push_back(MemberInput->getResolvedPath().getFullPath());
    else
      MemberNames.push_back(
          MemberInput->getResolvedPath().filename().getNativePath());
    llvm::NewArchiveMember Member(MemberInput->getMemoryBufferRef());
    Member.MemberName = MemberNames.back();
    Members.push_back(std::move(Member));

    ++CurrentNode;
  }

  if (Layout)
    Layout->recordInputActions(LayoutInfo::EndLib, nullptr);

  std::string ArchiveName = getStartLibArchiveName(IsThin, LibId);
  MemoryArea *MemArea = CachedArchiveArea;
  if (!MemArea) {
    eld::RegisterTimer ArchiveTimer("Build --start-lib archive",
                                    "Read all Input files",
                                    Config.getOptions().printTimingStats());
    llvm::Expected<std::unique_ptr<llvm::MemoryBuffer>> ExpArchiveBuf =
        llvm::writeArchiveToBuffer(Members,
                                   llvm::SymtabWritingMode::NormalSymtab,
                                   llvm::object::Archive::K_GNU,
                                   /*Deterministic=*/true, /*Thin=*/IsThin);
    if (!ExpArchiveBuf) {
      plugin::DiagnosticEntry DiagEntry =
          Config.getDiagEngine()->convertToDiagEntry(ExpArchiveBuf.takeError());
      Config.raiseDiagEntry(
          std::make_unique<plugin::DiagnosticEntry>(std::move(DiagEntry)));
      return false;
    }
    MemArea = make<MemoryArea>(std::move(*ExpArchiveBuf));
    Input::cacheMemoryAreaForPath(ArchiveName, MemArea);
  }

  auto *ArchiveInput = make<Input>(ArchiveName, LibAttributes,
                                   Config.getDiagEngine(), Input::Default);
  ArchiveInput->setRuleMatchingPathAndHash(ArchiveName);
  ArchiveInput->setResolvedPath(ArchiveName);
  ArchiveInput->setMemberNameHash(Input::computeFilePathHash(ArchiveName));
  ArchiveInput->setMemArea(MemArea);

  bool Success = ObjLinker->readAndProcessInput(ArchiveInput, IsPostLTOPhase);
  auto *TarWriter = LinkModule.getOutputTarWriter();
  InputFile *ArchiveFile = ArchiveInput->getInputFile();
  if (Success && TarWriter && ArchiveFile) {
    // Archive parsing populates the thin member list. Register the synthetic
    // archive once more so its archive/member mapping is available during
    // reproduction.
    ArchiveFile->setMappedPath(ArchiveName);
    ArchiveFile->setMappingFileKind(MappingFile::Kind::Archive);
    TarWriter->addInputFile(ArchiveFile, /*isLTOObject=*/false);
  }
  return Success;
}
