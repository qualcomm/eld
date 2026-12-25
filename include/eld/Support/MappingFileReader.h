//===- MappingFileReader.h-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_SUPPORT_MAPPINGFILEREADER_H
#define ELD_SUPPORT_MAPPINGFILEREADER_H

#include "eld/Config/LinkerConfig.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/PluginAPI/Expected.h"
#include "eld/Support/INIReader.h"

namespace eld {

/// \class MappingFileReader
/// \brief Reads a mapping.ini file and ensures it is only read once
class MappingFileReader {
public:
  MappingFileReader(const std::string &FileName)
      : Reader(std::make_unique<eld::INIReader>(FileName)) {}

  bool readMappingFile(eld::LinkerConfig &Config) {
    eld::INIReader *MappingReader = getReader();
    if (!MappingReader)
      return false;
    auto ReadResult =
        MappingReader->readINIFile(Config.getReproduceTarReader());
    if (!ReadResult)
      Config.raiseDiagEntry(std::move(ReadResult.error()));
    if (!ReadResult || !ReadResult.value())
      return false;
    for (const std::string &Category : MappingReader->getSections())
      for (const auto &[Key, Value] : (*MappingReader)[Category].getItems()) {
        if (Category == "StringMap")
          Config.addStringMapEntry(Key, Value);
        else
          Config.addMapping(Key, Value);
      }
    return true;
  }

private:
  eld::INIReader *getReader() const { return Reader.get(); }

  std::unique_ptr<eld::INIReader> Reader;
};
} // namespace eld

#endif
