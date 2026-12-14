//===- DiagnosticPrinter.h-------------------------------------------------===//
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
#ifndef ELD_DIAGNOSTICS_DIAGNOSTICPRINTER_H
#define ELD_DIAGNOSTICS_DIAGNOSTICPRINTER_H
#include "eld/Diagnostics/Diagnostic.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/Input.h"
#include "eld/PluginAPI/Expected.h"
#include "llvm/ADT/StringRef.h"
#include <atomic>
#include <mutex>

namespace eld {

class ProgressBar;

/** \class DiagnosticPrinter
 *  \brief DiagnosticPrinter provides the interface to customize diagnostic
 *  messages and output.
 */
class DiagnosticPrinter {
public:
  enum TraceType {
    TraceFiles = 0x1,
    TraceTrampolines = 0x2,
    TraceSymbols = 0x4,
    TraceCommandLine = 0x8,
    TraceGC = 0x10,
    TraceSym = 0x20,
    TraceLTO = 0x40,
    TraceAssignments = 0x80,
    TraceReloc = 0x100,
    TraceThreads = 0x200,
    TracePlugin = 0x400,
    TraceGCLive = 0x800,
    TraceWrap = 0x1000,
    TraceSection = 0x2000,
    TraceDynamicLinking = 0x4000,
    TraceMergeStrings = 0x8000,
    TraceLinkerScript = 0x10000,
    TraceUntar = 0x20000,
    TraceRelax = 0x40000,
    TraceMergeConstants = 0x80000,
    TraceSymDef = 0x100000,
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    TraceSymbolVersioning = 0x200000
#endif
  };

  enum Verbose : uint16_t { None = 0x0, Default = 0x1, VerboseLevel2 = 0x2 };

  enum VerifyType { VerifyReloc = 0x1 };

  DiagnosticPrinter(llvm::raw_ostream &Ostream, bool UseColor = false)
      : OStream(Ostream), NumErrors(0), NumFatalErrors(0), NumWarnings(0),
        NumCriticalWarnings(0), NumInternalErrors(0), UseColor(UseColor),
        VerboseLevel(Verbose::None) {}

  ~DiagnosticPrinter();

  enum StatsType { AllStats = 0xFF };

  void setTrace(uint32_t PTrace) { Trace |= PTrace; }

  bool traceTrampolines() const { return isTraceEnabled(TraceTrampolines); }

  bool traceAssignments() const { return isTraceEnabled(TraceAssignments); }

  bool traceFiles() const { return isTraceEnabled(TraceFiles); }

  bool traceSymbols() const { return isTraceEnabled(TraceSymbols); }

  bool traceDynamicLinking() const {
    return isTraceEnabled(TraceDynamicLinking);
  }

  bool traceCommandLine() const { return isTraceEnabled(TraceCommandLine); }

  bool traceGC() const { return isTraceEnabled(TraceGC); }

  bool traceGCLive() const { return isTraceEnabled(TraceGCLive); }

  bool traceSym() const { return isTraceEnabled(TraceSym); }

  bool traceReloc() const { return isTraceEnabled(TraceReloc); }

  bool traceThreads() const { return isTraceEnabled(TraceThreads); }

  bool tracePlugins() const { return isTraceEnabled(TracePlugin); }

  bool traceWrapSymbols() const { return isTraceEnabled(TraceWrap); }

  bool traceSection() const { return isTraceEnabled(TraceSection); }

  bool traceMergeStrings() const { return isTraceEnabled(TraceMergeStrings); }

  bool traceMergeConstants() const {
    return isTraceEnabled(TraceMergeConstants);
  }

  bool traceLinkerScript() const { return isTraceEnabled(TraceLinkerScript); }

  bool traceUntar() const { return isTraceEnabled(TraceUntar); }

  bool traceRelax() const { return isTraceEnabled(TraceRelax); }

  bool traceSymDef() const { return isTraceEnabled(TraceSymDef); }

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  bool traceSymbolVersioning() const {
    return isTraceEnabled(TraceSymbolVersioning);
  }
#else
  bool traceSymbolVersioning() const { return false; }
#endif

  uint32_t trace() const { return Trace; }

  uint32_t isVerbose() const { return VerboseLevel != Verbose::None; }

  bool isVerboseLevel2() const {
    return VerboseLevel == Verbose::VerboseLevel2;
  }

  void setVerbose(int8_t PVerboseLevel) {
    VerboseLevel = PVerboseLevel == Verbose::VerboseLevel2
                       ? Verbose::VerboseLevel2
                       : Verbose::Default;
  }

  void setVerify(uint32_t PVerify) { Verify |= PVerify; }

  uint32_t verify() { return Verify; }

  bool verifyReloc() { return Verify & VerifyReloc; }

  void setStats(uint32_t PStats) { Stats = PStats; }

  bool allStats() { return (Stats & AllStats); }

  void clear() {
    NumErrors.store(0);
    NumWarnings.store(0);
  }

  /// HandleDiagnostic - Handle this diagnostic, reporting it to the user or
  /// capturing it to a log as needed.
  eld::Expected<void> handleDiagnostic(DiagnosticEngine::Severity PSeverity,
                                       const Diagnostic &PInfo);

  /// Prints a diagnostic.
  ///
  /// Diagnostic is printed as:
  /// pluginName:type: outString
  void printDiagnostic(const enum llvm::raw_ostream::Colors Color,
                       llvm::StringRef Type, const std::string &OutString,
                       llvm::StringRef PluginName,
                       const DiagnosticLocation *Location = nullptr);

  unsigned int getNumErrors() const { return NumErrors.load(); }
  unsigned int getNumFatalErrors() const { return NumFatalErrors.load(); }
  unsigned int getNumWarnings() const { return NumWarnings.load(); }

  // If we are in NoInhibit exec mode, only fatal errors count.
  void setNoInhibitExec() { IsNoInhibitExec = true; }

  bool isNoInhibitExec() const { return IsNoInhibitExec; }

  void setUserErrorLimit(uint32_t Limit) { UserErrorLimit = Limit; }

  void setUserWarningLimit(uint32_t Limit) { UserWarningLimit = Limit; }

  // Increment fatal errors
  void recordFatalError() { ++NumFatalErrors; }

  void setUseColor(bool PUseColor) { UseColor = PUseColor; }

  void setProgressBar(ProgressBar *PProgressBar) { Progress = PProgressBar; }

protected:
  llvm::raw_ostream &OStream;
  std::atomic<unsigned int> NumErrors = 0;
  std::atomic<unsigned int> NumFatalErrors = 0;
  std::atomic<unsigned int> NumWarnings = 0;
  std::atomic<unsigned int> NumCriticalWarnings = 0;
  std::atomic<unsigned int> NumInternalErrors = 0;
  bool UseColor = false;
  Verbose VerboseLevel;
  uint32_t Trace = 0;
  uint32_t Verify = 0;
  uint32_t Stats = 0;
  uint32_t UserErrorLimit = 10;
  uint32_t UserWarningLimit = 10;
  bool IsNoInhibitExec = false;
  ProgressBar *Progress = nullptr;

  bool isTraceEnabled(TraceType Type) const {
    return isVerboseLevel2() || (Trace & Type);
  }
};

} // namespace eld

#endif
