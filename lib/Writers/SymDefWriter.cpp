//===- SymDefWriter.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Writers/SymDefWriter.h"
#include "eld/Core/Module.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"

using namespace llvm;
using namespace eld;

SymDefWriter::SymDefWriter(LinkerConfig &Config) : Config(Config) {}

eld::Expected<void> SymDefWriter::init() {
  std::error_code Error;
  const std::string Path = getConfig().getOptions().getSymDefFile();
  if (!Path.empty()) {
    SymDefFile =
        new llvm::raw_fd_ostream(Path.c_str(), Error, llvm::sys::fs::OF_None);
    if (Error && Path.c_str()[0] != '\0') {
      return std::make_unique<plugin::DiagnosticEntry>(
          plugin::FatalDiagnosticEntry(Diag::unable_to_write_symdef,
                                       {Path.c_str(), Error.message()}));
    }
  }
  return {};
}

SymDefWriter::~SymDefWriter() {
  if (SymDefFile) {
    SymDefFile->flush();
    delete SymDefFile;
  }
}

llvm::raw_ostream &SymDefWriter::outputStream() const {
  if (SymDefFile) {
    SymDefFile->flush();
    return *SymDefFile;
  }
  return llvm::errs();
}

void SymDefWriter::addHeader() {
  outputStream() << "#<"
                 << "SYMDEFS";
  if (getConfig().isSymDefStyleValid() && !getConfig().isSymDefStyleDefault())
    outputStream() << "-" << getConfig().getSymDefString();
  outputStream() << ">#"
                 << "\n";
  outputStream() << "#DO NOT EDIT#"
                 << "\n";
}

std::error_code SymDefWriter::writeSymDef(Module &LinkModule) {
  addHeader();
  std::vector<ResolveInfo *> &Symbols = LinkModule.getSymbols();
  for (auto &S : Symbols) {
    if (S->isDyn())
      continue;
    if (S->isAbsolute())
      continue;
    if (S->isLocal())
      continue;
    if ((S->getType() == ResolveInfo::Section) ||
        (S->getType() == ResolveInfo::File))
      continue;
    uint32_t Type = S->getType();
    StringRef TypeAsStr;
    switch (Type) {
    case ResolveInfo::NoType:
      TypeAsStr = "NOTYPE";
      break;
    case ResolveInfo::Function:
      TypeAsStr = "FUNC";
      break;
    case ResolveInfo::Object:
      TypeAsStr = "OBJECT";
      break;
    default:
      continue;
    }
    outputStream() << "0x";
    outputStream().write_hex(S->getOutputSymbol()->getValue());
    outputStream() << "\t";
    outputStream() << TypeAsStr;
    outputStream() << "\t";
    outputStream() << S->getNameData();
    outputStream() << "\n";
  }
  return std::error_code();
}
