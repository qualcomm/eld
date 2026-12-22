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
ScriptAction::ScriptAction(const std::string &PFileName, ScriptFile::Kind PKind,
                           const LinkerConfig &Config,
                           DiagnosticPrinter *Printer)
    : InputFileAction(PFileName, InputAction::Script, Printer),
      ScriptFileKind(PKind), ThisConfig(Config) {}

bool ScriptAction::activate(InputBuilder &PBuilder, const LinkerConfig &) {
  std::string Path = Name;
  auto &SearchDirs = ThisConfig.directories();
  const ReproduceTarReader *TarReader = ThisConfig.getReproduceTarReader();
  bool FoundInReplay = TarReader && TarReader->hasFile(Path);
  bool FoundInSearchDirs = false;
  // If replay does not have this script entry, keep normal filesystem/search
  // behavior so command-line scripts still work outside replay mode.
  if (!FoundInReplay && !ThisConfig.existsInChroot(Path)) {
    const eld::sys::fs::Path *Res =
        SearchDirs.find(Path, SearchDirs::SearchInputType::Script);
    if (Res == nullptr) {
      switch (ScriptFileKind) {
      case ScriptFile::LDScript:
        ThisConfig.raise(Diag::err_cannot_find_scriptfile)
            << "linker script" << Path;
        break;
      case ScriptFile::VersionScript:
        ThisConfig.raise(Diag::err_cannot_find_scriptfile)
            << "version script" << Path;
        break;
      case ScriptFile::DynamicList:
        ThisConfig.raise(Diag::err_cannot_find_scriptfile)
            << "dynamic list" << Path;
        break;
      default:
        break;
      }
      return false;
    }
    Path = Res->native();
    FoundInSearchDirs = true;
  }
  setFileName(Path);
  // SearchDirs already checked host paths; do not probe them under chroot
  // again.
  if (FoundInReplay || FoundInSearchDirs)
    I = PBuilder.createInputNode(Path);
  else if (!InputFileAction::activate(PBuilder, ThisConfig))
    return false;

  // Resolve the path so that the appropriate file has been read and the memory
  // area created for it.
  if (!I->resolvePath(ThisConfig, /*PathAlreadyResolved=*/FoundInSearchDirs))
    return false;

  // Create an InputFile and set the Input back.
  LinkerScriptFile *LSFile =
      make<eld::LinkerScriptFile>(I, ThisConfig.getDiagEngine());
  I->setInputFile(LSFile);

  return true;
}
