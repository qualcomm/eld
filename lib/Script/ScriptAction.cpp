//===- ScriptAction.cpp----------------------------------------------------===//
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

//===- ScriptAction.cpp- --------------------------------------------------===//
//===----------------------------------------------------------------------===//
#include "eld/Script/ScriptAction.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/InputBuilder.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Input/SearchDirs.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/ReproduceTarReader.h"
#include "llvm/Support/FileSystem.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ScriptAction
//===----------------------------------------------------------------------===//
ScriptAction::ScriptAction(const std::string &FileName, ScriptFile::Kind Kind,
                           DiagnosticPrinter *Printer)
    : InputFileAction(FileName, InputAction::Script, Printer),
      ScriptFileKind(Kind) {}

bool ScriptAction::activate(InputBuilder &Builder, const LinkerConfig &Config) {
  std::string Path = getFileName();
  auto &SearchDirs = Config.getSearchDirs();
  const ReproduceTarReader *TarReader = Config.getReproduceTarReader();
  bool FoundInReplay = TarReader && TarReader->hasFile(Path);
  bool FoundInSearchDirs = false;
  // If replay does not have this script entry, keep normal filesystem/search
  // behavior so command-line scripts still work outside replay mode.
  if (!FoundInReplay && !Config.existsInChroot(Path)) {
    const eld::sys::fs::Path *Res =
        SearchDirs.find(Path, SearchDirs::SearchInputType::Script);
    if (Res == nullptr) {
      switch (ScriptFileKind) {
      case ScriptFile::LDScript:
        Config.raise(Diag::err_cannot_find_scriptfile)
            << "linker script" << Path;
        break;
      case ScriptFile::VersionScript:
        Config.raise(Diag::err_cannot_find_scriptfile)
            << "version script" << Path;
        break;
      case ScriptFile::DynamicList:
        Config.raise(Diag::err_cannot_find_scriptfile)
            << "dynamic list" << Path;
        break;
      default:
        break;
      }
      return false;
    }
    Path = Res->getNativePath();
    FoundInSearchDirs = true;
  }
  setFileName(Path);
  // SearchDirs already checked host paths; do not probe them under chroot
  // again.
  if (FoundInReplay || FoundInSearchDirs)
    setInput(Builder.createInputNode(Path));
  else if (!InputFileAction::activate(Builder, Config))
    return false;

  // Resolve the path so that the appropriate file has been read and the memory
  // area created for it.
  Input *ScriptInput = getInput();
  if (!ScriptInput->resolvePath(Config,
                                /*PathAlreadyResolved=*/FoundInSearchDirs))
    return false;

  // Create an InputFile and set the Input back.
  LinkerScriptFile *LSFile =
      make<eld::LinkerScriptFile>(ScriptInput, Config.getDiagEngine());
  ScriptInput->setInputFile(LSFile);

  return true;
}
