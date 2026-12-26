//===- FileSystem.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Support/FileSystem.h"
#include "eld/Config/Config.h"
#include "eld/Support/Path.h"
#include "eld/Support/ReproduceTarReader.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/MemoryBuffer.h"
#include <vector>

/// Load Input files into a vector
/// \param lines The vector to load file contents into
std::error_code
eld::sys::fs::loadFileContents(llvm::StringRef FilePath,
                               std::vector<std::string> &Lines,
                               const ReproduceTarReader *TarReader) {
  if (TarReader) {
    // Replay path: read text files (mapping/response/ini/etc.) directly from
    // the in-memory tarball when available.
    auto bufferOrError = TarReader->findFile(FilePath);
    if (bufferOrError) {
      llvm::StringRef buffer = (*bufferOrError)->getBuffer();
      while (!buffer.empty()) {
        std::pair<llvm::StringRef, llvm::StringRef> lineAndRest =
            buffer.split('\n');
        std::string line =
            std::string(lineAndRest.first.data(), lineAndRest.first.size());
        Lines.push_back(line);
        buffer = lineAndRest.second;
      }
      return std::error_code();
    }
  }

  // Map in file list file.
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> memoryBuffer =
      llvm::MemoryBuffer::getFileOrSTDIN(FilePath);
  if (std::error_code error = memoryBuffer.getError())
    return error;
  llvm::StringRef buffer = memoryBuffer->get()->getBuffer();
  while (!buffer.empty()) {
    // Split off each line in the file.
    std::pair<llvm::StringRef, llvm::StringRef> lineAndRest =
        buffer.split('\n');
    llvm::StringRef line = lineAndRest.first;
    // Normalize Windows line endings for line-based parsers.
    line = line.rtrim('\r');
    Lines.push_back(line.str());
    buffer = lineAndRest.second;
  }
  return std::error_code();
}
