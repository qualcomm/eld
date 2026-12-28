//===- MsgHandler.cpp------------------------------------------------------===//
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
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Diagnostics/DiagnosticEngine.h"

using namespace eld;

MsgHandler::MsgHandler(DiagnosticEngine &Engine,
                       std::unique_lock<std::timed_mutex> AcquiredLock)
    : DiagEngine(Engine), Lock(std::move(AcquiredLock)) {}

MsgHandler::~MsgHandler() { emit(); }

bool MsgHandler::emit() {
  flushCounts();
  return DiagEngine.emit(std::move(Lock));
}

const MsgHandler &MsgHandler::setLocation(DiagnosticLocation Location) const {
  ASSERT(Location.isValid(), "Cannot attach an invalid diagnostic location");
  DiagEngine.getState().Location = std::move(Location);
  return *this;
}

void MsgHandler::addString(llvm::StringRef Text) const {
  assert(NumArgs < DiagnosticEngine::MaxArguments &&
         "Too many arguments to diagnostic!");
  DiagEngine.getState().ArgumentKinds[NumArgs] =
      DiagnosticEngine::ak_std_string;
  DiagEngine.getState().ArgumentStrs[NumArgs++] = Text.str();
}

void MsgHandler::addString(const std::string &Text) const {
  assert(NumArgs < DiagnosticEngine::MaxArguments &&
         "Too many arguments to diagnostic!");
  DiagEngine.getState().ArgumentKinds[NumArgs] =
      DiagnosticEngine::ak_std_string;
  DiagEngine.getState().ArgumentStrs[NumArgs++] = Text;
}

void MsgHandler::addTaggedVal(int64_t Value,
                              DiagnosticEngine::ArgumentKind Kind) const {
  assert(NumArgs < DiagnosticEngine::MaxArguments &&
         "Too many arguments to diagnostic!");
  DiagEngine.getState().ArgumentKinds[NumArgs] = Kind;
  DiagEngine.getState().ArgumentVals[NumArgs++] = Value;
}
