//===- SymDefReader.h------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_READERS_SYMDEFREADER_H
#define ELD_READERS_SYMDEFREADER_H

#include "eld/Readers/ObjectReader.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include <tuple>

namespace eld {

class InputFile;
class LinkerConfig;
class Module;

class SymDefReader : public ObjectReader {

public:
  SymDefReader(LinkerConfig &LinkConfig, Module &Mod);
  ~SymDefReader() override;

  /* read symdef header*/
  bool readHeader(InputFile &File, bool IsPostLTOPhase = false) override;
  bool readSymbols(InputFile &File, bool IsPostLTOPhase = false) override;
  bool readRelocations(InputFile &File) override;
  bool readSections(InputFile &File, bool IsPostLTOPhase = false) override;
  void processComment(llvm::StringRef Line);
  void getSymDefStyle(llvm::StringRef Line);

private:
  std::vector<std::tuple<uint64_t, ResolveInfo::Type, std::string>>
  readSymDefs(InputFile &File);

private:
  LinkerConfig &Config;
  Module &LinkModule;
};

} // namespace eld

#endif
