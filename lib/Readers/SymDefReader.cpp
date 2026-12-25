//===- SymDefReader.cpp----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/SymDefReader.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Input/Input.h"
#include "eld/LayoutMap/TextLayoutPrinter.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/SectionMap.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/NamePool.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/FileSystem.h"
#include <string>
#include <utility>

using namespace eld;
using namespace llvm;

/// constructor
SymDefReader::SymDefReader(LinkerConfig &LinkConfig, Module &Mod)
    : Config(LinkConfig), LinkModule(Mod) {}

SymDefReader::~SymDefReader() = default;

bool SymDefReader::readSymbols(InputFile &File, bool IsPostLTOPhase) {
  std::vector<std::tuple<uint64_t, ResolveInfo::Type, std::string>>
      Definitions = readSymDefs(File);
  if (Definitions.empty())
    return false;
  for (auto &Definition : Definitions) {
    uint64_t Value = std::get<0>(Definition);
    ResolveInfo::Type SymbolType = std::get<1>(Definition);
    std::string SymbolName = std::get<2>(Definition);
    if (LinkModule.getPrinter()->traceSymDef())
      Config.raise(Diag::note_read_from_symdef_file)
          << SymbolName << File.getInput()->decoratedPath();
    if (Config.isSymDefStyleProvide())
      LinkModule.getBackend().addSymDefProvideSymbol(SymbolName, SymbolType,
                                                     Value, &File);
    else {
      LinkModule.getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              &File, SymbolName, SymbolType, ResolveInfo::Define,
              ResolveInfo::Absolute,
              0x0,                 // size
              Value,               // value
              FragmentRef::null(), // FragRef
              ResolveInfo::Default,
              false,  // isPostLTOPhase
              false); // isBitCode
      if (LinkModule.getPrinter()->traceSymDef())
        Config.raise(Diag::note_resolving_from_symdef_file)
            << SymbolName << File.getInput()->decoratedPath();
    }
  }

  return true;
}

bool SymDefReader::readHeader(InputFile &File, bool IsPostLTOPhase) {
  return true;
}

void SymDefReader::getSymDefStyle(llvm::StringRef Line) {
  std::pair<StringRef, StringRef> LineAndRest = Line.split('-');
  LineAndRest = LineAndRest.second.split('>');
  Config.setSymDefStyle(LineAndRest.first);
}

void SymDefReader::processComment(llvm::StringRef Line) {
  if (Line.contains("#<SYMDEFS"))
    getSymDefStyle(Line);
}

std::vector<std::tuple<uint64_t, ResolveInfo::Type, std::string>>
SymDefReader::readSymDefs(InputFile &File) {
  StringRef Buffer = File.getContents();
  std::vector<std::tuple<uint64_t, ResolveInfo::Type, std::string>> Definitions;
  std::vector<std::tuple<uint64_t, ResolveInfo::Type, std::string>>
      EmptySymDefVector;

  while (!Buffer.empty()) {
    // Split off each line in the file.
    std::pair<StringRef, StringRef> LineAndRest = Buffer.split('\n');
    StringRef Line = LineAndRest.first.trim();
    // Comment lines starts with # or ;
    if (Line.empty() || Line.starts_with("#") || Line.starts_with(";")) {
      processComment(Line);
      Buffer = LineAndRest.second;
      continue;
    }
    Buffer = LineAndRest.first.trim();
    SmallVector<StringRef, 3> SymDefs;
    Buffer.split(SymDefs, "\t");
    uint64_t Value = 0;
    if (SymDefs.size() != 3)
      return EmptySymDefVector;
    // Read the symbol value.
    if (SymDefs[0].trim().getAsInteger(0, Value))
      return EmptySymDefVector;
    ResolveInfo::Type Type =
        llvm::StringSwitch<ResolveInfo::Type>(SymDefs[1].trim())
            .Case("NOTYPE", ResolveInfo::NoType)
            .Case("OBJECT", ResolveInfo::Object)
            .Case("FUNC", ResolveInfo::Function)
            .Default(ResolveInfo::CommonBlock);
    if (Type == ResolveInfo::CommonBlock)
      return EmptySymDefVector;
    Definitions.push_back(std::make_tuple(Value, Type, SymDefs[2].str()));
    Buffer = LineAndRest.second;
  }
  return Definitions;
}

bool SymDefReader::readSections(InputFile &File, bool IsPostLTOPhase) {
  return true;
}

bool SymDefReader::readRelocations(InputFile &File) { return true; }
