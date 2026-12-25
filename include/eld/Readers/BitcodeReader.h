//===- BitcodeReader.h-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_READERS_BITCODEREADER_H
#define ELD_READERS_BITCODEREADER_H

namespace eld::plugin {
class LinkerPlugin;
}

namespace eld {

class LinkerConfig;
class Module;
class InputFile;

class BitcodeReader {

public:
  BitcodeReader(LinkerConfig &LinkConfig, Module &Mod);
  ~BitcodeReader();

  bool readInput(InputFile &File, plugin::LinkerPlugin *LTOPlugin);

private:
  LinkerConfig &Config;
  Module &LinkModule;
};

} // namespace eld

#endif
