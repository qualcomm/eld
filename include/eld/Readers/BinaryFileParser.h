//===- BinaryFileParser.h--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_NEWREADERS_BINARYFILEPARSER_H
#define ELD_NEWREADERS_BINARYFILEPARSER_H
#include "eld/PluginAPI/Expected.h"

namespace eld {
class ELFSection;
class InputFile;
class Module;

/// BinaryFileParser parses binary format input files.
///
/// Parsing binary format input files is very simple. It consists of:
/// - Creating a section '.data' that contains the contents of the input file
///   as it is.
/// - Creating identification symbols to make the content usable by the
///   program: '_binary_${FileName}_start', '_binary_${FileName}_end' and
///   '_binary_${FileName}_size'.
class BinaryFileParser {
public:
  BinaryFileParser(Module &LinkModule) : LinkModule(LinkModule) {}

  eld::Expected<void> parseFile(InputFile &File);

private:
  Module &getModule() const { return LinkModule; }

  /// Returns the symbol prefix for '_start', '_end' and '_size' identification
  /// symbols.
  std::string getSymbolPrefix(const InputFile &File) const;

  /// Adds _binary_${File}_start, _binary_${File}_end, and _binary_${File}_size
  /// symbols.
  void addDescriptionSymbols(InputFile &File, ELFSection *DataSection);

  /// Creates the data section for binary format input file. The data section
  /// contains the binary file contents.
  ELFSection *createDataSection(InputFile &File);
  Module &LinkModule;
};

} // namespace eld
#endif
