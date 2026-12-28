//===- DiagnosticPrinter.cpp-----------------------------------------------===//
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
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Support/ProgressBar.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/Signals.h"

using namespace eld;

namespace {
const enum llvm::raw_ostream::Colors UnreachableColor = llvm::raw_ostream::RED;
const enum llvm::raw_ostream::Colors FatalColor = llvm::raw_ostream::YELLOW;
const enum llvm::raw_ostream::Colors ErrorColor = llvm::raw_ostream::RED;
const enum llvm::raw_ostream::Colors WarningColor = llvm::raw_ostream::MAGENTA;
const enum llvm::raw_ostream::Colors DebugColor = llvm::raw_ostream::CYAN;
const enum llvm::raw_ostream::Colors NoteColor = llvm::raw_ostream::GREEN;
const enum llvm::raw_ostream::Colors IgnoreColor = llvm::raw_ostream::BLUE;
const enum llvm::raw_ostream::Colors RemarkColor = llvm::raw_ostream::BLUE;
const enum llvm::raw_ostream::Colors VerboseColor = llvm::raw_ostream::CYAN;
const enum llvm::raw_ostream::Colors TraceColor = llvm::raw_ostream::CYAN;
} // namespace

DiagnosticPrinter::~DiagnosticPrinter() {
  // If error count equals error limit print a message to make user aware
  if (UserErrorLimit && (NumErrors.load() >= UserErrorLimit))
    printDiagnostic(
        ErrorColor, "Error",
        "Too many errors emitted, stopping now (use --error-limit=0 "
        "to see all errors)",
        /*pluginName=*/"");
  // If warning count equals warn limit print a message to make user aware
  if (UserWarningLimit && (NumWarnings.load() >= UserWarningLimit))
    printDiagnostic(WarningColor, "Warning",
                    "Too many warnings emitted (use --warn-limit=0 "
                    "to see all warnings)",
                    /*pluginName=*/"");
  // FIXME: Why clear the diagnostics stats in destructor?
  clear();
}

void DiagnosticPrinter::printDiagnostic(
    const enum llvm::raw_ostream::Colors Color, llvm::StringRef Type,
    const std::string &OutString, llvm::StringRef PluginName,
    const DiagnosticLocation *Location) {
  if (Progress)
    Progress->clear();
  if (UseColor)
    OStream.changeColor(Color, true);
  if (!PluginName.empty())
    OStream << PluginName << ":";
  if (!Type.empty())
    OStream << Type << ": ";
  if (UseColor)
    OStream.resetColor();
  if (Location && Location->isValid()) {
    OStream << Location->FileName << ":" << Location->Line;
    if (Location->Column != 0)
      OStream << ":" << Location->Column;
    OStream << ": ";
  }
  OStream << OutString << "\n";
  if (Progress)
    Progress->display(false);
}

/// HandleDiagnostic - Handle this diagnostic, reporting it to the user or
/// capturing it to a log as needed.
eld::Expected<void>
DiagnosticPrinter::handleDiagnostic(DiagnosticEngine::Severity Severity,
                                    const Diagnostic &Message) {
  if (Severity == DiagnosticEngine::Warning) {
    ++NumWarnings;
    // Skip printing warning messages above warning limit
    // Warning limit 0 is treated as no limit
    if (UserWarningLimit && getNumWarnings() >= UserWarningLimit)
      return {};
  }

  if (Severity == DiagnosticEngine::CriticalWarning)
    ++NumCriticalWarnings;

  if (Severity <= DiagnosticEngine::Error) {
    ++NumErrors;
    // Skip printing error messages above error limit
    // Error limit 0 is treated as no limit
    if (UserErrorLimit && getNumErrors() >= UserErrorLimit)
      return {};
  }

  if (Severity == DiagnosticEngine::Fatal)
    ++NumFatalErrors;

  if (Severity == DiagnosticEngine::InternalError)
    ++NumInternalErrors;

  std::string OutString;
  eld::Expected<void> ExpFormatRes = Message.format(OutString);
  if (!ExpFormatRes)
    return ExpFormatRes;

  auto PrintDiagnostic = [&](const enum llvm::raw_ostream::Colors Color,
                             llvm::StringRef Type) {
    const auto &Location = Message.getLocation();
    printDiagnostic(Color, Type, OutString, Message.getPluginName(),
                    Location ? &*Location : nullptr);
  };
  switch (Severity) {
  case DiagnosticEngine::Unreachable: {
    PrintDiagnostic(UnreachableColor, "Fatal");
    break;
  }
  case DiagnosticEngine::Fatal: {
    PrintDiagnostic(FatalColor, "Fatal");
    break;
  }
  case DiagnosticEngine::Error: {
    PrintDiagnostic(ErrorColor, "Error");
    break;
  }
  case DiagnosticEngine::CriticalWarning: {
    PrintDiagnostic(WarningColor, "CriticalWarning");
    break;
  }
  case DiagnosticEngine::Warning: {
    PrintDiagnostic(WarningColor, "Warning");
    break;
  }
  case DiagnosticEngine::Debug: {
    // show debug message only if verbose >= 0
    if (DiagnosticPrinter::isVerbose())
      PrintDiagnostic(DebugColor, "Debug");
    break;
  }
  case DiagnosticEngine::Note: {
    PrintDiagnostic(NoteColor, "Note");
    break;
  }
  case DiagnosticEngine::Remark: {
    PrintDiagnostic(RemarkColor, "Remark");
    break;
  }
  case DiagnosticEngine::Ignore: {
    if (DiagnosticPrinter::isVerbose())
      PrintDiagnostic(IgnoreColor, "Ignore");
    break;
  }
  case DiagnosticEngine::Verbose: {
    if (!DiagnosticPrinter::isVerbose())
      return {};
    PrintDiagnostic(VerboseColor, "Verbose");
    break;
  }
  case DiagnosticEngine::Trace: {
    PrintDiagnostic(TraceColor, "Trace");
    break;
  }
  case DiagnosticEngine::InternalError: {
    PrintDiagnostic(ErrorColor, "InternalError");
    break;
  }
  default:
    break;
  }

  switch (Severity) {
  case DiagnosticEngine::Unreachable: {
    if (Progress)
      Progress->clear();
    OStream << "\n\n";
    const auto &Location = Message.getLocation();
    printDiagnostic(FatalColor, "", OutString, /*pluginName=*/"",
                    Location ? &*Location : nullptr);
  }
    LLVM_FALLTHROUGH;

  /** fall through **/
  case DiagnosticEngine::Fatal: {
    // If we reached here, we are failing ungracefully. Run the interrupt
    // handlers
    // to make sure any special cleanups get done, in particular that we remove
    // files registered with RemoveFileOnSignal.
    break;
  }
  case DiagnosticEngine::Error:
  case DiagnosticEngine::Warning:
  default:
    break;
  }
  return {};
}
