//===- Input.cpp-----------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//

#include "eld/Config/LinkerConfig.h"
#include "eld/Input/InputFile.h"
#include "eld/Input/InputTree.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/ReproduceTarReader.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include <filesystem>

using namespace eld;

static unsigned int Order = 0;

llvm::StringRef Input::toString(Input::InputType Type) {
  switch (Type) {
  case Archive:
    return "archive";
  case DynObj:
    return "dynamic object";
  case Script:
    return "linker script";
  case Namespec:
    return "namespec";
  case ArchiveMember:
    return "archive member";
  case Internal:
    return "internal";
  case Default:
    return "default";
  }
  llvm_unreachable("Input::InputType out of range");
}

//===----------------------------------------------------------------------===//
// eld::Input
//===----------------------------------------------------------------------===//
Input::Input(std::string PName, DiagnosticEngine *DiagEngine,
             Input::InputType PType)
    : FileName(PName), Attr(), InputOrdinal(Order++), RuleMatchingPathHash(0),
      MemberNameHash(0), Type(PType), DiagEngine(DiagEngine) {}

Input::Input(std::string PName, const Attribute &Attr,
             DiagnosticEngine *DiagEngine, Input::InputType PType)
    : FileName(PName), Attr(Attr), InputOrdinal(Order++),
      RuleMatchingPathHash(0), MemberNameHash(0), Type(PType),
      DiagEngine(DiagEngine) {}

bool Input::resolvePathMappingFile(const LinkerConfig &PConfig) {
  // FileName is normally the hashed path from the reproduce response. When
  // --remap-inputs changed a logical path before reaching this function, use
  // the mapping in the other direction to find that hashed path.
  std::string MappedFileName = PConfig.getHashFromFile(FileName);
  ResolvedPath = eld::sys::fs::Path(PConfig.getFileFromHash(MappedFileName));
  std::string ResolvedPathStr = ResolvedPath->native();
  if (!isPathValid(FileName)) {
    return false;
  }
  RuleMatchingPath = ResolvedPathStr;
  RuleMatchingPathHash = computeFilePathHash(RuleMatchingPath);
  MemberNameHash = computeFilePathHash(FileName);
  MemoryArea *InputMem =
      Input::getMemoryAreaForPath(MappedFileName, PConfig.getDiagEngine());
  if (!InputMem)
    InputMem = createMemoryArea(MappedFileName, PConfig.getDiagEngine(),
                                PConfig.getReproduceTarReader());
  setMemArea(InputMem);
  // All queries to return the name of the Input return FileName for the main
  // driver.
  Name = FileName;
  return true;
}

bool Input::resolveMappedPath(const LinkerConfig &Config) {
  if (!Config.options().hasMappingFile() || isInternal())
    return false;

  // An unmapped namespec must retain normal -l search semantics. A namespec
  // with an explicit mapping entry still uses mapping-file behavior so normal
  // mapped links are unchanged.
  if (Type == Input::Namespec && !Config.hasMappingForFile(FileName))
    return false;

  return resolvePathMappingFile(Config);
}

bool Input::isPathValid(const std::string &Path) const {
  if (llvm::sys::fs::is_directory(Path)) {
    DiagEngine->raise(Diag::fatal_cannot_read_input_err)
        << Path << "Is a directory";
    return false;
  }
  return true;
}

std::string Input::expandSysrootMarkers(llvm::StringRef Name,
                                        const SearchDirs &PSearchDirs,
                                        DiagnosticEngine &DiagEngine) {
  llvm::StringRef Suffix;
  if (Name.starts_with("="))
    Suffix = Name.substr(1);
  else if (Name.starts_with("$SYSROOT"))
    Suffix = Name.substr(strlen("$SYSROOT"));
  else
    return Name.str();

  std::string ExpandedPath = Suffix.str();
  if (PSearchDirs.hasSysRoot())
    ExpandedPath = (PSearchDirs.sysroot().native() + Suffix).str();

  DiagEngine.raise(Diag::verbose_sysroot_expansion) << Name << ExpandedPath;
  return ExpandedPath;
}

/// \return True if path able to be resolved, otherwise false
bool Input::resolvePath(const LinkerConfig &PConfig, bool PathAlreadyResolved) {
  if (ResolvedPath)
    return true;
  // Apply --remap-inputs remappings (in order, first match wins).
  if (auto Replacement = PConfig.options().findRemapInput(FileName)) {
    if (PConfig.getPrinter()->isVerbose())
      PConfig.raise(Diag::verbose_remap_input) << FileName << *Replacement;
    OriginalFileName = FileName;
    FileName = std::move(*Replacement);
  }
  if (resolveMappedPath(PConfig))
    return true;
  auto &PSearchDirs = PConfig.directories();

  std::string ExpandedFileName = FileName;
  if (Type == Input::InputType::Script || Type == Input::InputType::Default)
    ExpandedFileName = expandSysrootMarkers(FileName, PSearchDirs, *DiagEngine);
  bool shouldApplyChroot = !PathAlreadyResolved;

  switch (Type) {
  default:
    ResolvedPath = eld::sys::fs::Path(ExpandedFileName);
    break;
  case Input::Internal:
    ResolvedPath = eld::sys::fs::Path(FileName);
    RuleMatchingPath = FileName;
    // FIXME: We should set the hash here. It is not set to maintain
    // the existing behaviour.
    // RuleMatchingPathHash = computeFilePathHash(RuleMatchingPath);
    return true;
  }
  if (Type == Input::Script && !PathAlreadyResolved) {
    const ReproduceTarReader *TarReader = PConfig.getReproduceTarReader();
    if (shouldPrependSysrootToScriptInput(PConfig)) {
      ResolvedPath = PSearchDirs.sysroot();
      ResolvedPath->append(ExpandedFileName);
    }
    bool ExistsOnDisk = PConfig.existsInChroot(ResolvedPath->native());
    // During --replay, script files may exist only in the tarball.
    bool ExistsInReplay =
        TarReader && TarReader->hasFile(ResolvedPath->native());
    if (!ExistsOnDisk && !ExistsInReplay) {
      // FIXME: Should we use expanded filename here?
      const eld::sys::fs::Path *P =
          PSearchDirs.find(FileName, SearchDirs::SearchInputType::Script);
      if (P != nullptr) {
        ResolvedPath = *P;
        shouldApplyChroot = false;
      }
    }
  }
  if (Type == Input::Namespec) {
    const eld::sys::fs::Path *NameSpecPath = nullptr;
    if (Attr.isStatic()) {
      // with --static, we must search an archive.
      NameSpecPath =
          PSearchDirs.find(FileName, SearchDirs::SearchInputType::Archive);
    } else {
      // otherwise, with --Bdynamic, we can find either an archive or a
      // shared object.
      NameSpecPath =
          PSearchDirs.find(FileName, SearchDirs::SearchInputType::DynObj);
    }
    if (nullptr == NameSpecPath) {
      DiagEngine->raise(Diag::err_cannot_find_namespec) << FileName;
      return false;
    }
    ResolvedPath = *NameSpecPath;
    shouldApplyChroot = false;
  }

  RuleMatchingPath = ResolvedPath->native();
  if (shouldApplyChroot) {
    ResolvedPath =
        eld::sys::fs::Path(PConfig.applyChroot(ResolvedPath->native()));
  }

  std::string ResolvedPathStr = ResolvedPath->native();
  if (!isPathValid(ResolvedPathStr)) {
    return false;
  }

  RuleMatchingPathHash = computeFilePathHash(RuleMatchingPath);
  MemberNameHash = computeFilePathHash(FileName);
  MemoryArea *InputMem =
      Input::getMemoryAreaForPath(ResolvedPathStr, PConfig.getDiagEngine());
  if (!InputMem)
    InputMem = Input::createMemoryArea(ResolvedPathStr, PConfig.getDiagEngine(),
                                       PConfig.getReproduceTarReader());
  if (!InputMem)
    return false;
  setMemArea(InputMem);
  // All queries to return the name of the Input return FileName for the main
  // driver.
  Name = FileName;
  return true;
}

bool Input::shouldPrependSysrootToScriptInput(
    const LinkerConfig &Config) const {
  auto &searchDirs = Config.directories();
  if (!searchDirs.hasSysRoot())
    return false;
  if (Type != Input::Script)
    return false;
  if (FileName.empty() || FileName[0] != '/')
    return false;

  // Only apply sysroot for INPUT/GROUP entries when we know which script they
  // came from and that script is inside sysroot.
  if (!ParentScriptFile)
    return false;

  Input *scriptInput = ParentScriptFile->getInput();

  std::string scriptPath = scriptInput->getResolvedPath().getFullPath();
  std::string sysrootPath = searchDirs.sysroot().getFullPath();

  return scriptPath.size() >= sysrootPath.size() &&
         scriptPath.compare(0, sysrootPath.size(), sysrootPath) == 0;
}

void Input::setInputFile(InputFile *Inp) { IF = Inp; }

void Input::overrideInputFile(InputFile *Inp) { IF = Inp; }

llvm::StringRef Input::getFileContents() const {
  // FIXME: The assert should instead be:
  // ASSERT(MemArea, "Missing memory buffer!");
  ASSERT(MemArea && MemArea->size(), "zero sized!");
  return MemArea->getContents();
}

Input::~Input() { IF = nullptr; }

std::string Input::getDecoratedRelativePath(const std::string &Basepath) const {
  if (isInternal())
    return decoratedPath(/*showAbsolute=*/false);
  std::error_code Ec;
  std::filesystem::path P =
      std::filesystem::relative(getResolvedPath().getFullPath(), Basepath, Ec);
  if (Ec || !std::filesystem::exists(Basepath)) {
    DiagEngine->raise(Diag::warn_unable_to_compute_relpath)
        << getResolvedPath().native() << Basepath;
    return decoratedPath(/*showAbsolute=*/false);
  }
  return P.string();
}

llvm::hash_code Input::computeFilePathHash(llvm::StringRef FilePath) {
  return llvm::hash_combine(FilePath);
}

std::unordered_map<std::string, MemoryArea *>
    Input::ResolvedPathToMemoryAreaMap;

MemoryArea *Input::getMemoryAreaForPath(const std::string &Filepath,
                                        DiagnosticEngine *DiagEngine) {
  auto Iter = ResolvedPathToMemoryAreaMap.find(Filepath);
  if (Iter == ResolvedPathToMemoryAreaMap.end())
    return nullptr;
  DiagEngine->raise(Diag::verbose_reusing_prev_memory_mapping) << Filepath;
  return Iter->second;
}

MemoryArea *Input::createMemoryArea(const std::string &Filepath,
                                    DiagnosticEngine *DiagEngine,
                                    const ReproduceTarReader *TarReader) {
  DiagEngine->raise(Diag::verbose_mapping_file_into_memory) << Filepath;
  MemoryArea *InputMem = make<MemoryArea>(Filepath);
  if (!InputMem->Init(DiagEngine, TarReader))
    return nullptr;
  ResolvedPathToMemoryAreaMap[Filepath] = InputMem;
  return InputMem;
}

void Input::cacheMemoryAreaForPath(const std::string &Filepath,
                                   MemoryArea *Area) {
  ResolvedPathToMemoryAreaMap[Filepath] = Area;
}
