//===- OutputTarWriter.h---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_SUPPORT_OUTPUTTARWRITER_H
#define ELD_SUPPORT_OUTPUTTARWRITER_H

#include "eld/Input/ArchiveFile.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/Support/INIWriter.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/TarWriter.h"
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace eld {

class LinkerConfig;
class MappingFile;
class Module;
class ProgressBar;

/// \class OutputTarWriter
/// \brief OutputTarWriter uses llvm::TarWriter to create --response tarball
/// output
class OutputTarWriter {
public:
  /// Create an OutputTarWriter
  OutputTarWriter(LinkerConfig &LinkConfig);

  /// Create Output File.
  bool createOutput();

  /// Add an inputfile to this tarball
  /// \param File the file to add to this tarball
  void addInputFile(const eld::InputFile *File, bool IsLTOObject);

  /// Adds mapping.ini file to this tarball
  bool createMappingFile();

  /// Adds response.txt file to this tarball
  bool createResponseFile(llvm::StringRef Response);

  /// Adds version.txt file to this tarball
  bool createVersionFile();

  /// Compresses the tar ball in zlib format. Can be uncompressed with pigz
  bool doCompress();

  /// Write the tarball to disk
  bool writeOutput(bool ShowProgress);

  /// \returns the name of the version file in this tarball
  llvm::StringRef getVersionFileName() const;

  /// \returns the name of the output Tarball file
  llvm::StringRef getTarFileName() const;

  /// \returns the name of the mapping file between path and hash
  llvm::StringRef getMappingFileName() const;

  /// creates an inputfile from an existing file and adds it to the tarball
  void createAndAddFile(std::string Filename, std::string ResolvedPath,
                        MappingFile::Kind Kind, bool IsLTOObject);

  void createAndAddPlugin(std::string Filename, std::string ResolvedPath);

  void createAndAddConfigFile(std::string Filename, std::string ResolvedPath);

  void createAndAddScriptFile(std::string Filename, std::string ResolvedPath);

  void addPluginGeneratedFile(const std::string &Filename);

  void createAndAddCacheFile(std::string Filename);

  // writes a single file and increments the progress bar
  void writeFile(llvm::StringRef Name, llvm::StringRef Contents);

  /// \returns path rewritten as sha2 hash
  std::string rewritePath(llvm::StringRef Path);

  bool hasInput(llvm::StringRef Path) const { return InputMap.contains(Path); }

  const std::string getMappings() const;

  /// \returns vector of filenames of LTO objects
  std::vector<std::string> &getLTOObjects() { return LTOELFFiles; }

  operator bool() const { return !!Tar; }

  /// Adds all the members of the thin archive AF in the reproducer.
  void addThinArchiveMembers(const ArchiveFile *AF);

  void addStringMapping(const std::string &Key, const std::string &Val) {
    StringMappings[Key] = Val;
  }

private:
  std::string getHashAndExtension(const Input *Ipt) const;

  LinkerConfig &Config;
  eld::ProgressBar *WriteProgress = nullptr;
  std::unique_ptr<llvm::TarWriter> Tar = nullptr;
  std::unique_ptr<eld::INIWriter> INIFileWriter = nullptr;
  std::vector<std::string> LTOELFFiles;
  std::unordered_set<eld::Input *> PluginInputs;
  llvm::StringMap<const eld::InputFile *> InputMap;
  llvm::StringRef MappingFileName = "mapping.ini";
  llvm::StringRef VersionFileName = "version.txt";
  llvm::StringRef ResponseFileName = "response.txt";
  llvm::StringRef VersionContents;
  llvm::StringRef ResponseContents;
  std::string TemporaryCacheFile;
  std::string tarFileName;
  std::string OutputPath;
  std::string TarFilePath;
  bool Compress = false;
  bool Verbose = false;
  std::unordered_map<std::string, std::string> StringMappings;
};
} // namespace eld

#endif
