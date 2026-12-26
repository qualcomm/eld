//===- OutputTarWriter.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Support/OutputTarWriter.h"
#include "eld/Config/Version.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Input/ArchiveMemberInput.h"
#include "eld/Support/MappingFile.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/ProgressBar.h"
#include "llvm/Support/Compression.h"
#include "llvm/Support/Path.h"
#include <unordered_map>

using namespace eld;

/// Create an OutputTarWriter
OutputTarWriter::OutputTarWriter(LinkerConfig &LinkConfig)
    : Config(LinkConfig),
      Compress(Config.getOptions().getCompressReproduceTar()),
      Verbose(Config.getPrinter()->isVerbose()) {}

bool OutputTarWriter::createOutput() {
  OutputPath = Config.getOptions().getTarFile();
  std::string OutputFileName = Config.getOptions().outputFileName();
  std::string BaseName = std::string(llvm::sys::path::filename(OutputFileName));
  // By default TarFilePath points to the tar file
  TarFilePath = OutputPath;
  // If we want to compress the files, then let us create a tempoary file.
  if (Compress) {
    if (!llvm::compression::zlib::isAvailable()) {
      Config.raise(Diag::zlib_not_available);
      return false;
    }
    llvm::SmallString<256> OutputFileName;
    std::error_code EC =
        llvm::sys::fs::createTemporaryFile(BaseName, ".tar", OutputFileName);
    if (EC)
      return false;
    TarFilePath = std::string(OutputFileName);
  }
  llvm::Expected<std::unique_ptr<llvm::TarWriter>> TarOrErr =
      llvm::TarWriter::create(TarFilePath, "reproduce." + BaseName);
  if (!TarOrErr) {
    Config.raise(Diag::fail_to_create_tarball)
        << TarFilePath << llvm::toString(TarOrErr.takeError());
    return false;
  }
  Tar = std::move(*TarOrErr);
  return true;
}

/// Add an inputfile to this tarball
/// \param File the file to add to this tarball
void OutputTarWriter::addInputFile(const InputFile *File, bool IsLTOObject) {
  auto *Ipt = File->getInput();
  if (IsLTOObject)
    LTOELFFiles.push_back(Ipt->getName());
  if (File->getMappingFileKind() == MappingFile::Kind::Plugin)
    PluginInputs.insert(Ipt);
  InputMap[File->getMappedPath()] = File;
  if (const ArchiveFile *AF = llvm::dyn_cast<ArchiveFile>(File))
    if (AF->isThinArchive())
      addThinArchiveMembers(AF);
}

std::string OutputTarWriter::getHashAndExtension(const Input *Ipt) const {
  // Returns filename passed to the linker along with the file hash.
  return std::string(
             llvm::sys::path::filename(Ipt->getInputFile()->getMappedPath())) +
         "." + std::to_string(Ipt->getResolvedPathHash());
}

/// Create mapping.ini file of input filepath to its sha2 hash + file extension
/// \returns true if the file was created sucessfully
bool OutputTarWriter::createMappingFile() {
  if (INIFileWriter == nullptr)
    INIFileWriter = std::make_unique<INIWriter>();
  for (const auto &Pair : InputMap) {
    const auto *F = Pair.second;
    auto *Ipt = F->getInput();
    auto Hash = MappingFile::getPathWithDirectory(getHashAndExtension(Ipt),
                                                  F->getMappingFileKind());
    if (PluginInputs.find(Ipt) != PluginInputs.end())
      Hash = "./" + Hash;
    std::string Path = Pair.first().str();
    if (Verbose)
      Config.raise(Diag::adding_ini_hash_entry) << Path << Hash;
    std::string Category = MappingFile::getMappingCategoryForInputFile(*F);
    (*INIFileWriter)[Category][Path] = Hash;
  }

  for (const auto &P : StringMappings) {
    (*INIFileWriter)["StringMap"][P.first] = P.second;
  }

  if (Verbose)
    Config.raise(Diag::created_mapping_file)
        << getMappingFileName() << getMappings();
  return true;
}

void OutputTarWriter::writeFile(llvm::StringRef Name,
                                llvm::StringRef Contents) {
  Tar->append(Name, Contents);
  WriteProgress->incrementAndDisplayProgress();
}

bool OutputTarWriter::doCompress() {
  auto Ipt = MemoryArea(getTarFileName());
  Ipt.Init(Config.getDiagEngine());
  llvm::SmallVector<uint8_t, 0> Compressed;
  (void)llvm::compression::zlib::compress(
      llvm::arrayRefFromStringRef(Ipt.getContents()), Compressed,
      llvm::compression::zlib::BestSizeCompression);
  std::error_code Error;
  llvm::raw_fd_ostream *File =
      new llvm::raw_fd_ostream(OutputPath, Error, llvm::sys::fs::OF_None);
  if (Error) {
    Config.raise(Diag::unable_to_write_compressed_tar) << OutputPath;
    return false;
  }
  *File << llvm::toStringRef(Compressed).str();
  delete File;
  llvm::sys::fs::remove(TarFilePath);
  return true;
}

/// Append mapping, response, version files to the tar file and write it to
/// disk \returns true if the writes succeed, false otherwise
bool OutputTarWriter::writeOutput(bool ShowProgress) {
  if (!createOutput())
    return false;
  if (INIFileWriter == nullptr)
    return false;
  Config.raise(Diag::creating_tarball) << getTarFileName();
  auto Contents = getMappings();
  if (Verbose)
    Config.raise(Diag::adding_mappingfile_to_tarball) << getMappingFileName();
  WriteProgress =
      make<ProgressBar>(InputMap.size() + 3, 80, ShowProgress, llvm::errs());
  Config.getDiagEngine()->getPrinter()->setProgressBar(WriteProgress);
  writeFile(getMappingFileName(), Contents);
  writeFile(getVersionFileName(), VersionContents);
  writeFile(ResponseFileName, ResponseContents);
  for (const auto &P : InputMap) {
    auto *Ipt = P.second->getInput();
    writeFile(MappingFile::getPathWithDirectory(getHashAndExtension(Ipt),
                                                P.second->getMappingFileKind()),
              P.second->getContents());
  }
  if (Compress) {
    bool Success = doCompress();
    Config.getDiagEngine()->getPrinter()->setProgressBar(nullptr);
    if (Success)
      WriteProgress->finish();
    else
      WriteProgress->stop();
    return Success;
  }
  Config.getDiagEngine()->getPrinter()->setProgressBar(nullptr);
  WriteProgress->finish();
  return true;
}

/// create the version file but do not write append it yet to the tarball
/// \returns true if successful, false otherwise
bool OutputTarWriter::createVersionFile() {
  if (Verbose)
    Config.raise(Diag::creating_version_file) << getVersionFileName();
  auto eldVersion = getELDVersion();
  auto LlvmVersion = getLLVMVersion();
  VersionContents =
      Saver.save("ELD: " + eldVersion.str() + " LLVM: " + LlvmVersion);
  return !eldVersion.empty();
}

bool OutputTarWriter::createResponseFile(llvm::StringRef Response) {
  ResponseContents = Saver.save(Response);
  if (Verbose)
    Config.raise(Diag::created_response_file) << ResponseFileName << Response;
  return true;
}

llvm::StringRef OutputTarWriter::getVersionFileName() const {
  return VersionFileName;
}

llvm::StringRef OutputTarWriter::getTarFileName() const { return TarFilePath; }

llvm::StringRef OutputTarWriter::getMappingFileName() const {
  return MappingFileName;
}

// Why do we take both filename and resolved path as an input here?
void OutputTarWriter::createAndAddFile(std::string Filename,
                                       std::string ResolvedPath,
                                       MappingFile::Kind Kind,
                                       bool IsLTOObject) {
  auto *Ipt = make<Input>(ResolvedPath, Config.getDiagEngine(), Input::Default);
  if (!Ipt->resolvePath(Config, /*PathAlreadyResolved=*/true))
    return;
  Ipt->setName(Filename);
  auto *IptFile = make<InputFile>(Ipt, Config.getDiagEngine());
  IptFile->setMappingFileKind(Kind);
  IptFile->setContents(!Ipt->getSize() ? "" : Ipt->getFileContents());
  IptFile->setMappedPath(Filename);
  Ipt->setInputFile(IptFile);
  addInputFile(IptFile, IsLTOObject);
}

void OutputTarWriter::createAndAddPlugin(std::string Filename,
                                         std::string ResolvedPath) {
  createAndAddFile(Filename, ResolvedPath, MappingFile::Kind::Plugin,
                   /*isLTO*/ false);
}

void OutputTarWriter::createAndAddConfigFile(std::string Filename,
                                             std::string ResolvedPath) {
  createAndAddFile(Filename, ResolvedPath, MappingFile::Kind::Config,
                   /*isLTO*/ false);
}

void OutputTarWriter::addPluginGeneratedFile(const std::string &Filename) {
  createAndAddFile(Filename, Filename, MappingFile::Kind::Miscellaneous, false);
}

void OutputTarWriter::createAndAddScriptFile(std::string Filename,
                                             std::string ResolvedPath) {
  createAndAddFile(Filename, ResolvedPath, MappingFile::LinkerScript,
                   /*isLTO*/ false);
}

void OutputTarWriter::createAndAddCacheFile(std::string Filename) {
  createAndAddFile(Filename, Filename, MappingFile::CacheFile, /*isLTO*/ false);
}

std::string OutputTarWriter::rewritePath(llvm::StringRef Path) {
  if (auto Entry = InputMap.find(Path); Entry != InputMap.end()) {
    const InputFile *IptFile = Entry->second;
    return MappingFile::getPathWithDirectory(
        getHashAndExtension(IptFile->getInput()),
        IptFile->getMappingFileKind());
  }
  auto Basename = llvm::sys::path::filename(Path);
  return Basename.str();
}

const std::string OutputTarWriter::getMappings() const {
  std::stringstream Mappings;
  Mappings << *INIFileWriter;
  return Mappings.str();
}

void OutputTarWriter::addThinArchiveMembers(const ArchiveFile *AF) {
  ASSERT(AF->isThinArchive(), "Must only be called for thin archives!");
  for (Input *Inp : AF->getAllMembers()) {
    ArchiveMemberInput *Mem = llvm::cast<eld::ArchiveMemberInput>(Inp);
    InputFile *MemFile = Mem->getInputFile();
    MemFile->setMappedPath(Mem->getName());
    MemFile->setMappingFileKind(MappingFile::Kind::ObjectFile);
    std::string MemberKey = AF->getMappedPath() +
                            MappingFile::getThinArchiveMemSeparator() +
                            MemFile->getMappedPath();
    InputMap[MemberKey] = MemFile;
  }
}
