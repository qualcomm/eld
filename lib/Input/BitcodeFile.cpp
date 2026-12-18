//===- BitcodeFile.cpp-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Input/BitcodeFile.h"
#include "eld/PluginAPI/LinkerPlugin.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/Object/ELF.h"

using namespace eld;

BitcodeFile::BitcodeFile(Input *I, DiagnosticEngine *PDiagEngine)
    : ObjectFile(I, InputFile::BitcodeFileKind, PDiagEngine) {
  if (I->getSize())
    Contents = I->getFileContents();
  DiagEngine = PDiagEngine;
}

BitcodeFile::~BitcodeFile() {}

/// Helper function to create a LTO module from a file.
bool BitcodeFile::createLTOInputFile(const std::string &PModuleID,
                                     bool IncludeLocalSymbols) {

  ModuleID = PModuleID;

  llvm::Expected<std::unique_ptr<llvm::lto::InputFile>> IFOrErr =
      llvm::lto::InputFile::create(llvm::MemoryBufferRef(Contents, ModuleID),
                                   IncludeLocalSymbols);
  if (!IFOrErr) {
    DiagEngine->raise(Diag::fatal_cannot_make_module)
        << getInput()->decoratedPath() << llvm::toString(IFOrErr.takeError());
    return false;
  }

  LTOInputFile = std::move(*IFOrErr);

  inferObjectInfo();

  return true;
}

std::unique_ptr<llvm::lto::InputFile> BitcodeFile::takeLTOInputFile() {
  return std::move(LTOInputFile);
}

bool BitcodeFile::createPluginModule(plugin::LinkerPlugin &Plugin,
                                     uint64_t ModuleHash) {
  plugin::LTOModule *Module =
      Plugin.CreateLTOModule(plugin::BitcodeFile(*this), ModuleHash);
  if (!Module)
    return false;
  PluginModule = Module;
  return true;
}

void BitcodeFile::setInputSectionForSymbol(const ResolveInfo &R, Section &S) {
  InputSectionForSymbol[&R] = &S;
}

Section *BitcodeFile::getInputSectionForSymbol(const ResolveInfo &R) const {
  auto It = InputSectionForSymbol.find(&R);
  return It != InputSectionForSymbol.end() ? It->second : nullptr;
}

bool BitcodeFile::setResolveInfoForLTOSymbol(unsigned Index,
                                             ResolveInfo &Info) {
  if (!isValidLTOSymbolIndex(Index))
    return false;
  if (ResolveInfoForLTOSymbol.size() <= Index)
    ResolveInfoForLTOSymbol.resize(static_cast<size_t>(Index) + 1);
  ResolveInfoForLTOSymbol[Index] = &Info;
  return true;
}

ResolveInfo *BitcodeFile::getResolveInfoForLTOSymbol(unsigned Index) const {
  if (Index >= ResolveInfoForLTOSymbol.size())
    return nullptr;
  return ResolveInfoForLTOSymbol[Index];
}

uint16_t BitcodeFile::inferMachine(const llvm::Triple &t) const {
  switch (t.getArch()) {
  case llvm::Triple::aarch64:
    return llvm::ELF::EM_AARCH64;
  case llvm::Triple::arm:
  case llvm::Triple::thumb:
    return llvm::ELF::EM_ARM;
  case llvm::Triple::hexagon:
    return llvm::ELF::EM_HEXAGON;
  case llvm::Triple::riscv32:
  case llvm::Triple::riscv64:
    return llvm::ELF::EM_RISCV;
  case llvm::Triple::x86_64:
    return llvm::ELF::EM_X86_64;
  default:
    DiagEngine->raise(Diag::fatal_unsupported_bit_code_file)
        << t.getArchName() << getInput()->decoratedPath();
    break;
  }
  return llvm::ELF::EM_NONE;
}

ObjectFile::ELFKind BitcodeFile::inferELFKind(const llvm::Triple &t) const {
  if (t.isLittleEndian())
    return t.isArch64Bit() ? ObjectFile::ELFKind::ELF64LEKind
                           : ObjectFile::ELFKind::ELF32LEKind;
  return t.isArch64Bit() ? ObjectFile::ELFKind::ELF64BEKind
                         : ObjectFile::ELFKind::ELF32BEKind;
}

uint8_t BitcodeFile::inferOSABI(const llvm::Triple &t) const {
  return llvm::ELF::ELFOSABI_NONE;
}

void BitcodeFile::inferObjectInfo() {
  llvm::Triple LTOObjTriple(LTOInputFile->getTargetTriple());
  setELFKind(inferELFKind(LTOObjTriple));
  setMachine(inferMachine(LTOObjTriple));
  setOSABI(inferOSABI(LTOObjTriple));
}
