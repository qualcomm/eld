//===- ScriptReader.cpp----------------------------------------------------===//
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

#include "eld/Script/ScriptReader.h"
#include "eld/Core/Module.h"
#include "eld/Input/InputBuilder.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Script/ScriptFile.h"
#include "eld/ScriptParser/ScriptParser.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/Path.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Process.h"
#include <istream>
#include <sstream>

using namespace eld;

ScriptReader::ScriptReader() {
  std::optional<std::string> ScriptDebug =
      llvm::sys::Process::GetEnv("LDSCRIPT_DEBUG");
  if (ScriptDebug && *ScriptDebug == "true") {
    setTraceScanning();
    setTraceParsing();
  }
}

ScriptReader::~ScriptReader() = default;

bool ScriptReader::readScript(LinkerConfig &Config, ScriptFile &Script) {
  return readLinkerScriptUsingNewParser(Config, Script);
}

bool ScriptReader::readLinkerScriptUsingNewParser(LinkerConfig &Config,
                                                  ScriptFile &Script) {
  v2::ScriptParser NewScriptParser(Config, Script);
  NewScriptParser.parse();
  return Config.getDiagEngine()->diagnose();
}
