//===- MemoryArea.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Support/MemoryArea.h"
#include "eld/Diagnostics/Diagnostic.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/ReproduceTarReader.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/MemoryBufferRef.h"

using namespace eld;

//===--------------------------------------------------------------------===//
// MemoryArea
//===--------------------------------------------------------------------===//
MemoryArea::MemoryArea(llvm::StringRef InputFileName)
    : FileName(InputFileName) {}

bool MemoryArea::Init(DiagnosticEngine *DiagEngine,
                      const ReproduceTarReader *TarReader) {
  if (TarReader) {
    auto BufferOrErr = TarReader->findFile(FileName);
    if (BufferOrErr) {
      // The returned buffer retains the tar entry identifier while viewing
      // bytes owned by the replay tar.
      Buffer = std::move(*BufferOrErr);
      return true;
    }
  }

  auto BufferOrErr = llvm::MemoryBuffer::getFile(FileName);
  if (auto EC = BufferOrErr.getError()) {
    DiagEngine->raise(Diag::fatal_cannot_read_input_err)
        << FileName << EC.message();
    return false;
  }
  Buffer = std::move(*BufferOrErr);
  return true;
}

MemoryArea::MemoryArea(std::unique_ptr<llvm::MemoryBuffer> InputBuffer)
    : Buffer(std::move(InputBuffer)) {}

MemoryArea::MemoryArea(llvm::MemoryBufferRef BufferRef)
    : Buffer(llvm::MemoryBuffer::getMemBuffer(
          BufferRef, /*RequiresNullTerminator=*/false)) {}

MemoryArea *MemoryArea::CreateCopy(llvm::StringRef Contents) {
  std::unique_ptr<llvm::MemoryBuffer> Buffer =
      llvm::MemoryBuffer::getMemBufferCopy(Contents);
  return make<MemoryArea>(std::move(Buffer));
}

MemoryArea *MemoryArea::CreateRef(llvm::StringRef Contents,
                                  std::string BufferName,
                                  bool IsNullTerminated) {
  std::unique_ptr<llvm::MemoryBuffer> Buffer =
      llvm::MemoryBuffer::getMemBuffer(Contents, BufferName, IsNullTerminated);
  return make<MemoryArea>(std::move(Buffer));
}

std::unique_ptr<MemoryArea>
MemoryArea::CreateUniqueRef(const std::string &FileName, const uint8_t *Data,
                            size_t Length, bool IsNullTerminated) {
  std::unique_ptr<llvm::MemoryBuffer> Buffer = llvm::MemoryBuffer::getMemBuffer(
      llvm::StringRef(reinterpret_cast<const char *>(Data), Length), FileName,
      IsNullTerminated);
  return std::make_unique<MemoryArea>(std::move(Buffer));
}

llvm::StringRef MemoryArea::request(size_t Offset, size_t Length) const {
  return llvm::StringRef(getContents().data() + Offset, Length);
}

size_t MemoryArea::size() const {
  return (Buffer ? Buffer->getBufferSize() : 0);
}

llvm::StringRef MemoryArea::getName() const {
  return Buffer->getBufferIdentifier();
}
