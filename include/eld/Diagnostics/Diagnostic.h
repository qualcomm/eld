//===- Diagnostic.h--------------------------------------------------------===//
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
#ifndef ELD_DIAGNOSTICS_DIAGNOSTIC_H
#define ELD_DIAGNOSTICS_DIAGNOSTIC_H

#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/PluginAPI/Expected.h"
#include "eld/Script/Plugin.h"
#include <optional>
#include <string>

namespace eld {

/** \class Diagnostic
 *  \brief Diagnostic provides current status to DiagnosticPrinters.
 */
class Diagnostic {
public:
  Diagnostic(DiagnosticEngine &Engine);

  ~Diagnostic();

  DiagnosticEngine::DiagIDType getID() const {
    assert(DiagEngine.state().ID.has_value() && "Invalid diagnostic state!");
    return DiagEngine.state().ID.value();
  }

  unsigned int getNumArgs() const { return DiagEngine.state().NumArgs; }

  const std::optional<DiagnosticLocation> &getLocation() const {
    return DiagEngine.state().Location;
  }

  DiagnosticEngine::ArgumentKind getArgKind(unsigned int ArgIndex) const {
    assert(ArgIndex < getNumArgs() && "Argument index is out of range!");
    return (DiagnosticEngine::ArgumentKind)DiagEngine.state()
        .ArgumentKinds[ArgIndex];
  }

  const std::string &getArgStdStr(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_std_string &&
           "Invalid argument accessor!");
    return DiagEngine.state().ArgumentStrs[ArgIndex];
  }

  const char *getArgCStr(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_c_string &&
           "Invalid argument accessor!");
    return reinterpret_cast<const char *>(
        static_cast<intptr_t>(DiagEngine.state().ArgumentVals[ArgIndex]));
  }

  int getArgSInt(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_sint &&
           "Invalid argument accessor!");
    return (int)DiagEngine.state().ArgumentVals[ArgIndex];
  }

  long long getArgSLongLong(unsigned Idx) const {
    assert(getArgKind(Idx) == DiagnosticEngine::ak_slonglong &&
           "Invalid argument accessor!");
    return (long long)DiagEngine.state().ArgumentVals[Idx];
  }

  unsigned int getArgUInt(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_uint &&
           "Invalid argument accessor!");
    return (unsigned int)DiagEngine.state().ArgumentVals[ArgIndex];
  }

  unsigned long long getArgULongLong(unsigned long long ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_ulonglong &&
           "Invalid argument accessor!");
    return (unsigned long long)DiagEngine.state().ArgumentVals[ArgIndex];
  }

  bool getArgBool(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) == DiagnosticEngine::ak_bool &&
           "Invalid argument accessor!");
    return (bool)DiagEngine.state().ArgumentVals[ArgIndex];
  }

  int64_t getRawVals(unsigned int ArgIndex) const {
    assert(getArgKind(ArgIndex) != DiagnosticEngine::ak_std_string &&
           "Invalid argument accessor!");
    return DiagEngine.state().ArgumentVals[ArgIndex];
  }

  // format - format this diagnostic into string, subsituting the formal
  // arguments. The result is appended at on the Output.
  eld::Expected<void> format(std::string &Output) const;

  // format - format the given formal string, subsituting the formal
  // arguments. The result is appended at on the Output.
  eld::Expected<void> format(const char *FormatBegin, const char *FormatEnd,
                             std::string &Output) const;

  /// If the diagnostic is raised by a plugin, then return the name of the
  /// corresponding plugin; Otherwise return an empty string.
  std::string getPluginName() const {
    const Plugin *Plugin = DiagEngine.state().Plugin;
    if (Plugin)
      return Plugin->getPluginName();
    return "";
  }

private:
  const char *findMatch(char MatchChar, const char *FormatBegin,
                        const char *FormatEnd) const;

private:
  DiagnosticEngine &DiagEngine;
};

} // namespace eld

#endif
