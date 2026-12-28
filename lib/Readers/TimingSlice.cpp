//===- TimingSlice.cpp-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/TimingSlice.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/Support/Chrono.h"
#include "llvm/Support/raw_ostream.h"
#include <ctime>

using namespace llvm::sys;
using namespace std::chrono;

// returns start time as date string in local time
// YYYY-MM-DD HH:MM:SS
std::string eld::TimingSlice::getDate() const {
  TimePoint<> Time =
      system_clock::time_point{microseconds(getBeginningOfTime())};
  std::string S;
  llvm::raw_string_ostream OS(S);
  llvm::format_provider<TimePoint<>>::format(Time, OS, "%F %H:%M:%S");
  return OS.str();
}

int64_t eld::TimingSlice::microsToSeconds(uint64_t Micros) const {
  return duration_cast<seconds>(microseconds(Micros)).count();
}

int64_t eld::TimingSlice::getDurationSeconds() const {
  return microsToSeconds(getDuration());
}

eld::TimingSlice::TimingSlice(llvm::StringRef Slice,
                              llvm::StringRef InputFileName,
                              DiagnosticEngine *DiagEngine) {
  readSlice(Slice, InputFileName, DiagEngine);
}

eld::TimingSlice::TimingSlice(uint64_t StartTime, uint64_t Elapsed,
                              llvm::StringRef Name)
    : BeginningOfTime(StartTime), Duration(Elapsed), ModuleName(Name) {}

bool eld::TimingSlice::readSlice(llvm::StringRef Slice,
                                 llvm::StringRef InputFileName,
                                 DiagnosticEngine *DiagEngine) {
  // should hold at least two 8 byte integers plus module name
  if (Slice.size() <= 16) {
    DiagEngine->raise(Diag::unexpected_section_size)
        << Slice.size() << getTimingSectionName() << InputFileName;
    return false;
  }

  uint64_t TimingValues[2];
  std::memcpy(TimingValues, Slice.data(), sizeof(TimingValues));
  if (TimingValues[0] > 0 && TimingValues[1] > 0) {
    setData(TimingValues[0], TimingValues[1]);
  } else {
    DiagEngine->raise(Diag::invalid_timing_value)
        << TimingValues[0] << getTimingSectionName() << InputFileName;
    return false;
  }

  // remaining bytes hold module name
  ModuleName = Slice.slice(16, Slice.size());
  return true;
}

void eld::TimingSlice::setData(uint64_t StartTime, uint64_t Elapsed) {
  BeginningOfTime = StartTime;
  Duration = Elapsed;
}
