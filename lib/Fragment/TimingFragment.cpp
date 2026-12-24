//===- TimingFragment.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Fragment/TimingFragment.h"
#include "eld/Core/Module.h"
#include "eld/Support/Memory.h"
#include "llvm/Support/BinaryStreamWriter.h"

using namespace eld;

TimingFragment::TimingFragment(uint64_t StartTime, uint64_t Duration,
                               llvm::StringRef ModuleName, ELFSection *Section)
    : Fragment(Fragment::Type::Timing, Section),
      TimeSlice(make<TimingSlice>(StartTime, Duration, ModuleName)) {}

TimingFragment::TimingFragment(llvm::StringRef Slice,
                               llvm::StringRef InputFileName,
                               ELFSection *Section,
                               DiagnosticEngine *DiagEngine)
    : Fragment(Fragment::Type::Timing, Section),
      TimeSlice(make<TimingSlice>(Slice, InputFileName, DiagEngine)) {}

TimingFragment::~TimingFragment() = default;

size_t TimingFragment::getSize() const {
  if (isNull())
    return 0;
  return 8 + 8 + getTimingSlice()->getModuleName().size() + 1;
}

void TimingFragment::setData(uint64_t StartTime, uint64_t Duration) {
  TimeSlice->setData(StartTime, Duration);
}

void TimingFragment::dump(llvm::raw_ostream &OS) {
  uint32_t FragmentSize = getSize();
  uint8_t *Buf = new uint8_t[FragmentSize];
  llvm::MutableArrayRef<uint8_t> Data =
      llvm::MutableArrayRef(Buf, FragmentSize);
  llvm::BinaryStreamWriter Writer(Data, llvm::endianness::little);

  const TimingSlice *Slice = getTimingSlice();
  llvm::Error WriteError =
      Writer.writeInteger<uint64_t>(Slice->getBeginningOfTime());
  if (!WriteError)
    llvm::consumeError(std::move(WriteError));
  WriteError = Writer.writeInteger<uint64_t>(Slice->getDuration());
  if (!WriteError)
    llvm::consumeError(std::move(WriteError));
  WriteError = Writer.writeCString(Slice->getModuleName());
  if (!WriteError)
    llvm::consumeError(std::move(WriteError));

  std::string LinkStats(reinterpret_cast<const char *>(Data.data()),
                        FragmentSize);
  OS << LinkStats;
  delete[] Buf;
}

eld::Expected<void> TimingFragment::emit(MemoryRegion &Region, Module &,
                                         const LinkerConfig &Config) {
  std::string Contents;
  llvm::raw_string_ostream Stream(Contents);
  dump(Stream);
  uint8_t *Out = Region.begin() + getOffset(Config.getDiagEngine());
  memcpy(Out, Stream.str().c_str(), getSize());
  return {};
}
