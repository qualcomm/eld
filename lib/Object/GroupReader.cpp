//===- GroupReader.cpp-----------------------------------------------------===//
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

#include "eld/Object/GroupReader.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Readers/ArchiveParser.h"
#include "eld/Support/RegisterTimer.h"

using namespace eld;

GroupReader::GroupReader(Module &LinkModule, ObjectLinker *ObjLinker)
    : LinkModule(LinkModule), ObjLinker(ObjLinker) {}

GroupReader::~GroupReader() = default;

bool GroupReader::readGroup(InputBuilder::InputIteratorT &CurrentNode,
                            LinkerConfig &Config, bool IsPostLTOPhase) {
  LayoutInfo *Layout = LinkModule.getLayoutInfo();

  Module::LibraryList &ArchiveLibraries = LinkModule.getArchiveLibraryList();
  size_t FirstGroupArchive = ArchiveLibraries.size();

  if (Layout) {
    Layout->recordInputActions(LayoutInfo::StartGroup, nullptr);
    Layout->recordGroup();
  }

  // first time read the sub-tree
  while ((*CurrentNode)->getKind() != Node::GroupEnd) {

    FileNode *InputNode = llvm::dyn_cast<FileNode>(*CurrentNode);
    if (!InputNode) {
      ++CurrentNode;
      continue;
    }
    Input *GroupInput = InputNode->getInput();
    // Resolve the path.
    if (!GroupInput->resolvePath(Config))
      return false;

    if (!ObjLinker->readAndProcessInput(GroupInput, IsPostLTOPhase))
      return false;

    if (GroupInput->getInputFile()->getKind() ==
        InputFile::GNULinkerScriptKind) {
      if (!ObjLinker->readInputs(
              llvm::dyn_cast<eld::LinkerScriptFile>(GroupInput->getInputFile())
                  ->getNodes()))
        return false;
    }

    ++CurrentNode;
  }

  size_t PreviousNamePoolSize = 0;
  size_t CurrentNamePoolSize = 0;
  // Traverse all archives in the group.
  do {
    PreviousNamePoolSize = LinkModule.getNamePool().getNumGlobalSize();
    for (auto ArchiveIt = ArchiveLibraries.begin() + FirstGroupArchive,
              ArchiveEnd = ArchiveLibraries.end();
         ArchiveIt != ArchiveEnd; ++ArchiveIt) {
      InputFile &Archive = **ArchiveIt;
      if (Archive.getInput()->getAttribute().isWholeArchive())
        continue;
      eld::Expected<uint32_t> ExpNumObjects =
          ObjLinker->getArchiveParser()->parseFile(Archive);
      if (!ExpNumObjects) {
        Config.raise(Diag::error_read_archive)
            << Archive.getInput()->decoratedPath();
        Config.raiseDiagEntry(std::move(ExpNumObjects.error()));
        return false;
      }
    }
    CurrentNamePoolSize = LinkModule.getNamePool().getNumGlobalSize();
    if (Layout)
      Layout->recordGroup();
  } while (PreviousNamePoolSize != CurrentNamePoolSize);

  if (Layout)
    Layout->recordInputActions(LayoutInfo::EndGroup, nullptr);

  return true;
}
