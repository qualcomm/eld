//===- TimingSlice.h-------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_READERS_TIMINGSLICE_H
#define ELD_READERS_TIMINGSLICE_H

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/DataTypes.h"
#include <chrono>
#include <string>

namespace eld {

class DiagnosticEngine;

// Represents the data of a single module in timing section
class TimingSlice {
public:
  explicit TimingSlice(llvm::StringRef Slice, llvm::StringRef InputFileName,
                       DiagnosticEngine *DiagEngine);

  explicit TimingSlice(uint64_t StartTime, uint64_t Elapsed,
                       llvm::StringRef Name);

  bool readSlice(llvm::StringRef Slice, llvm::StringRef InputFileName,
                 DiagnosticEngine *DiagEngine);

  void setData(uint64_t StartTime, uint64_t Elapsed);

  std::string getDate() const;

  int64_t getDurationSeconds() const;

  // duration in microseconds
  uint64_t getDuration() const { return Duration; }

  // start time unix epoch microseconds
  uint64_t getBeginningOfTime() const { return BeginningOfTime; }

  // name of input file to which this timing data belongs
  llvm::StringRef getModuleName() const { return ModuleName; }

  // return name of the timing section
  llvm::StringRef getTimingSectionName() const { return ".note.qc.timing"; }

private:
  int64_t microsToSeconds(uint64_t Micros) const;

  uint64_t BeginningOfTime = 0;
  uint64_t Duration = 0;
  llvm::StringRef ModuleName;
};

} // namespace eld
#endif
