//===- ELFExecObjParser.h--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_READERS_ELFEXECOBJPARSER_H
#define ELD_READERS_ELFEXECOBJPARSER_H
#include "eld/PluginAPI/Expected.h"
#include "eld/Readers/ELFReaderBase.h"
namespace eld {
class LinkerConfig;
class Module;
class ELFReaderBase;

class ELFExecObjParser {
public:
  ELFExecObjParser(LinkerConfig &Config, Module &LinkModule);

  /// This function returns the machine information encoded in the ELF
  /// header. This is used then to create the appropriate backend for
  /// rest of the link steps. In any link step this should be called only
  /// once
  eld::Expected<uint16_t> getMachine(InputFile &Input);

  eld::Expected<bool> parseFile(InputFile &Input);

private:
  LinkerConfig &getConfig() const { return Config; }
  Module &getModule() const { return LinkModule; }

  LinkerConfig &Config;
  Module &LinkModule;
};

} // namespace eld
#endif
