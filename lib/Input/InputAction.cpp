//===- InputAction.cpp-----------------------------------------------------===//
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

#include "eld/Input/InputAction.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Config/Version.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputBuilder.h"
#include "eld/Input/InputTree.h"
#include "eld/Input/SearchDirs.h"
#include "eld/Support/FileSystem.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/ReproduceTarReader.h"
#include "eld/Support/Utils.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// Base Positional Option
//===----------------------------------------------------------------------===//
InputAction::InputAction(InputAction::InputActionKind Kind,
                         DiagnosticPrinter *Printer)
    : Kind(Kind) {}

InputAction::~InputAction() = default;

//===----------------------------------------------------------------------===//
// InputFileAction
//===----------------------------------------------------------------------===//
InputFileAction::InputFileAction(std::string Name, DiagnosticPrinter *Printer)
    : InputAction(InputAction::InputFile, Printer), Name(Name) {}

InputFileAction::InputFileAction(std::string Name,
                                 InputAction::InputActionKind Kind,
                                 DiagnosticPrinter *Printer)
    : InputAction(Kind, Printer), Name(Name) {}

bool InputFileAction::activate(InputBuilder &Builder,
                               const LinkerConfig &Config) {
  // Skip null file.
  if (eld::utility::isNullDevice(getFileName()))
    return true;

  std::string ExpandedName = Input::expandSysrootMarkers(
      getFileName(), Config.getSearchDirs(), *Config.getDiagEngine());

  std::string CheckPath = Config.applyChroot(ExpandedName);
  auto File = llvm::sys::fs::openNativeFileForRead(CheckPath);
  if (!File) {
    llvm::consumeError(File.takeError());
    Builder.getDiagEngine()->raise(Diag::fatal_cannot_read_input)
        << ExpandedName;
    return false;
  }
  llvm::sys::fs::closeFile(*File);
  setInput(Builder.createInputNode(getFileName()));
  return true;
}

bool ReplayInputFileAction::activate(InputBuilder &Builder,
                                     const LinkerConfig &Config) {
  const ReproduceTarReader *TarReader = Config.getReproduceTarReader();
  // Replay-sourced positional inputs must come from the replay tarball.
  if (TarReader && TarReader->hasFile(getFileName())) {
    setInput(Builder.createInputNode(getFileName()));
    return true;
  }
  Builder.getDiagEngine()->raise(Diag::fatal_cannot_read_input)
      << getFileName();
  return false;
}

//===----------------------------------------------------------------------===//
// NamespecAction
//===----------------------------------------------------------------------===//
NamespecAction::NamespecAction(const std::string &LibraryNamespec,
                               DiagnosticPrinter *Printer)
    : InputAction(InputAction::Namespec, Printer),
      NamespecValue(LibraryNamespec) {}

bool NamespecAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  InputNode = Builder.createDeferredInput(getNamespec(), Input::Namespec);
  return true;
}

//===----------------------------------------------------------------------===//
// StartGroupAction
//===----------------------------------------------------------------------===//
StartGroupAction::StartGroupAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::StartGroup, Printer) {}

bool StartGroupAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.enterGroup();
  return true;
}

//===----------------------------------------------------------------------===//
// StartLibAction
//===----------------------------------------------------------------------===//
StartLibAction::StartLibAction(DiagnosticPrinter *Printer, bool IsThin)
    : InputAction(InputAction::StartLib, Printer), IsThin(IsThin) {}

bool StartLibAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.enterLib(IsThin);
  return true;
}

//===----------------------------------------------------------------------===//
// EndGroupAction
//===----------------------------------------------------------------------===//
EndGroupAction::EndGroupAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::EndGroup, Printer) {}

bool EndGroupAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.exitGroup();
  return true;
}

//===----------------------------------------------------------------------===//
// EndLibAction
//===----------------------------------------------------------------------===//
EndLibAction::EndLibAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::EndLib, Printer) {}

bool EndLibAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.exitLib();
  return true;
}

//===----------------------------------------------------------------------===//
// WholeArchiveAction
//===----------------------------------------------------------------------===//
WholeArchiveAction::WholeArchiveAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::WholeArchive, Printer) {}

bool WholeArchiveAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().setWholeArchive();
  return true;
}

//===----------------------------------------------------------------------===//
// NoWholeArchiveAction
//===----------------------------------------------------------------------===//
NoWholeArchiveAction::NoWholeArchiveAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::NoWholeArchive, Printer) {}

bool NoWholeArchiveAction::activate(InputBuilder &Builder,
                                    const LinkerConfig &) {
  Builder.getAttributes().unsetWholeArchive();
  return true;
}

//===----------------------------------------------------------------------===//
// AsNeededAction
//===----------------------------------------------------------------------===//
AsNeededAction::AsNeededAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::AsNeeded, Printer) {}

bool AsNeededAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().setAsNeeded();
  return true;
}

//===----------------------------------------------------------------------===//
// NoAsNeededAction
//===----------------------------------------------------------------------===//
NoAsNeededAction::NoAsNeededAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::NoAsNeeded, Printer) {}

bool NoAsNeededAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().unsetAsNeeded();
  return true;
}

//===----------------------------------------------------------------------===//
// PushStateAction
//===----------------------------------------------------------------------===//
PushStateAction::PushStateAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::PushState, Printer) {}

bool PushStateAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.pushState();
  return true;
}

//===----------------------------------------------------------------------===//
// PopStateAction
//===----------------------------------------------------------------------===//
PopStateAction::PopStateAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::PopState, Printer) {}

bool PopStateAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.popState();
  return true;
}

//===----------------------------------------------------------------------===//
// AddNeededAction
//===----------------------------------------------------------------------===//
AddNeededAction::AddNeededAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::AddNeeded, Printer) {}

bool AddNeededAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().setAddNeeded();
  return true;
}

//===----------------------------------------------------------------------===//
// NoAddNeededAction
//===----------------------------------------------------------------------===//
NoAddNeededAction::NoAddNeededAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::NoAddNeeded, Printer) {}

bool NoAddNeededAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().unsetAddNeeded();
  return true;
}

//===----------------------------------------------------------------------===//
// BDynamicAction
//===----------------------------------------------------------------------===//
BDynamicAction::BDynamicAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::BDynamic, Printer) {}

bool BDynamicAction::activate(InputBuilder &Builder,
                              const LinkerConfig &Config) {
  // For partial links prefer archive libraries over shared objects
  if (Config.isLinkPartial())
    Builder.getAttributes().setStatic();
  else
    Builder.getAttributes().setDynamic();
  return true;
}

//===----------------------------------------------------------------------===//
// BStaticAction
//===----------------------------------------------------------------------===//
BStaticAction::BStaticAction(DiagnosticPrinter *Printer)
    : InputAction(InputAction::BStatic, Printer) {}

bool BStaticAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  Builder.getAttributes().setStatic();
  return true;
}

//===----------------------------------------------------------------------===//
// DefSymAction
//===----------------------------------------------------------------------===//
DefSymAction::DefSymAction(std::string AssignmentText,
                           DiagnosticPrinter *Printer)
    : InputAction(InputAction::DefSym, Printer), Assignment(AssignmentText) {}

// FIXME: add an assignment of type DefSym. This is so strange to create a
// Defsym Expression and create an input for it.
bool DefSymAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  std::string FileName =
      (llvm::Twine("Expression(Defsym)") + llvm::Twine(getAssignment())).str();
  Input *ScriptInput = Builder.createInputNode(FileName, true /*isSpecial*/);
  ScriptInput->setInputType(Input::Script);
  ScriptInput->setIsDefSym();
  ScriptInput->setRuleMatchingPathAndHash(FileName);
  ScriptInput->setResolvedPath(FileName);
  auto EqualsPos = Assignment.find('=');
  if (EqualsPos != std::string::npos)
    Assignment = Assignment.substr(0, EqualsPos) + " = " +
                 Assignment.substr(EqualsPos + 1);
  Assignment.append(";");
  Builder.setMemory(*ScriptInput, &Assignment[0], Assignment.size());
  return true;
}

InputFormatAction::InputFormatAction(const std::string &InputFormat,
                                     DiagnosticPrinter *Printer)
    : InputAction(InputAction::InputActionKind::InputFormat, Printer),
      InputFormat(InputFormat) {}

bool InputFormatAction::activate(InputBuilder &Builder, const LinkerConfig &) {
  if (InputFormat == "binary")
    Builder.getAttributes().setIsBinary(true);
  else if (InputFormat == "default")
    Builder.getAttributes().setIsBinary(false);
  else {
    Builder.getDiagEngine()->raise(Diag::error_invalid_input_format)
        << InputFormat;
    return false;
  }
  return true;
}

//===----------------------------------------------------------------------===//
// VersionAction
//===----------------------------------------------------------------------===//
VersionAction::VersionAction(const std::vector<std::string> &SupportedTargets,
                             DiagnosticPrinter *Printer)
    : InputAction(InputAction::InputActionKind::Version, Printer),
      SupportedTargets(SupportedTargets) {}

bool VersionAction::activate(InputBuilder &, const LinkerConfig &Config) {
  // The first line's first two words are deliberately "GNU"/"ld", ending in
  // nothing but the bare version number. Build systems that identify the
  // linker by parsing --version output (e.g. the Linux kernel's
  // scripts/ld-version.sh) look for a first line whose first two words are
  // exactly "GNU"/"ld" and take the last word on that line as the version;
  // without this, such scripts reject eld as an "unknown linker".
  llvm::outs() << "GNU ld compatible linker - eld " << eld::getELDVersion()
               << "\n";
  llvm::outs() << "Supported Targets: ";
  for (const auto &Target : SupportedTargets)
    llvm::outs() << Target << " ";
  llvm::outs() << "\n";
  return true;
}
