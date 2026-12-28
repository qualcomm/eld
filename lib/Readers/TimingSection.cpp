//===- TimingSection.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/TimingSection.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Fragment/TimingFragment.h"
#include "eld/Input/InputFile.h"
#include "eld/Readers/TimingSlice.h"

bool eld::TimingSection::readContents(llvm::StringRef SectionData,
                                      DiagnosticEngine *DiagEngine) {
  uint32_t SliceStart = 0;
  uint32_t BytesRead = 0;
  uint32_t ContentsSize = SectionData.size();
  const std::string &InputFileName =
      getInputFile()->getInput()->decoratedPath();
  while (BytesRead < ContentsSize) {
    auto SliceEnd = SectionData.find('\0', SliceStart + 16);
    // should always end with null terminated string
    if (SliceEnd == std::string::npos) {
      DiagEngine->raise(Diag::no_string_in_timing)
          << getTimingSectionName() << InputFileName;
      return false;
    }
    addFragmentAndUpdateSize(
        eld::make<TimingFragment>(SectionData.slice(SliceStart, SliceEnd),
                                  InputFileName, this, DiagEngine));
    BytesRead += SliceEnd - SliceStart + 1;
    SliceStart = SliceEnd + 1;
  }
  ASSERT(BytesRead == ContentsSize, "Failed to read timing slice");
  return true;
}

eld::TimingSection::TimingSection(DiagnosticEngine *DiagEngine,
                                  llvm::StringRef SectionData,
                                  uint32_t SectionSize, uint32_t Flags,
                                  InputFile *File)
    : ELFSection(LinkerSectionKind::Timing, ".note.qc.timing", Flags,
                 /*EntSize=*/1,
                 /*AddrAlign=*/0, /*Type=*/0, /*Info=*/0, /*Link=*/nullptr,
                 /*SectionSize=*/0, /*PAddr=*/0) {
  // should hold at least two 8 byte integers plus module name
  setInputFile(File);
  const std::string &InputFileName = File->getInput()->decoratedPath();
  if (SectionSize <= 16) {
    DiagEngine->raise(Diag::unexpected_section_size)
        << SectionSize << getTimingSectionName() << InputFileName;
    return;
  }
  if (Flags) {
    DiagEngine->raise(Diag::invalid_section_flag)
        << Flags << getTimingSectionName() << InputFileName;
    return;
  }
  readContents(SectionData, DiagEngine);
}
