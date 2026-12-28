//===- MsgHandler.h--------------------------------------------------------===//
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
#ifndef ELD_DIAGNOSTICS_MSGHANDLER_H
#define ELD_DIAGNOSTICS_MSGHANDLER_H
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Support/Path.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include <mutex>
#include <sstream>
#include <string>

#ifndef NDEBUG
#define ASSERT(condition, message)                                             \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::stringstream ss;                                                    \
      ss << "Assertion `" #condition "` failed in " << __FILE__ << " line "    \
         << __LINE__ << ": " << message;                                       \
      llvm::report_fatal_error(llvm::Twine(ss.str()));                         \
    }                                                                          \
  } while (false)
#else
#define ASSERT(condition, message) ((void)0)
#endif

namespace eld {

/** \class MsgHandler
 *  \brief MsgHandler controls the timing to output message.
 */
class MsgHandler {
public:
  MsgHandler(DiagnosticEngine &Engine,
             std::unique_lock<std::timed_mutex> AcquiredLock);
  ~MsgHandler();

  bool emit();

  /// Attach a source location to this diagnostic.
  const MsgHandler &setLocation(DiagnosticLocation Location) const;

  void addString(llvm::StringRef Text) const;

  void addString(const std::string &Text) const;

  void addTaggedVal(int64_t Value, DiagnosticEngine::ArgumentKind Kind) const;

private:
  void flushCounts() { DiagEngine.getState().NumArgs = NumArgs; }

private:
  DiagnosticEngine &DiagEngine;
  mutable unsigned int NumArgs = 0;
  std::unique_lock<std::timed_mutex> Lock;
};

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    llvm::StringRef Text) {
  Handler.addString(Text);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    const std::string &Text) {
  Handler.addString(Text);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    const sys::fs::Path &Path) {
  Handler.addString(Path.getNativePath());
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    const char *Str) {
  Handler.addTaggedVal(reinterpret_cast<intptr_t>(Str),
                       DiagnosticEngine::ak_c_string);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler, int Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_sint);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    unsigned int Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_uint);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler, long Value) {
  constexpr DiagnosticEngine::ArgumentKind Kind =
      sizeof(long) == sizeof(int) ? DiagnosticEngine::ak_sint
                                  : DiagnosticEngine::ak_slonglong;
  Handler.addTaggedVal(Value, Kind);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    long long Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_slonglong);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    unsigned long Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_ulonglong);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler,
                                    unsigned long long Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_ulonglong);
  return Handler;
}

inline const MsgHandler &operator<<(const MsgHandler &Handler, bool Value) {
  Handler.addTaggedVal(Value, DiagnosticEngine::ak_bool);
  return Handler;
}

} // namespace eld

#endif
