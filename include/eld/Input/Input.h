//===- Input.h-------------------------------------------------------------===//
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

#ifndef ELD_INPUT_INPUT_H
#define ELD_INPUT_INPUT_H

#include "eld/Input/InputTree.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/Path.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include <unordered_map>
#include <vector>

namespace eld {

class DiagnosticEngine;
class InputFile;
class LinkerConfig;
class MemoryArea;
class ReproduceTarReader;
class SearchDirs;
class WildcardPattern;
class DiagnosticPrinter;

/** \class Input
 *  \brief Input provides the information of a input file.
 */
class Input {
public:
  enum InputType {
    Archive,       // This is used mainly by -Bstatic
    DynObj,        // This is used mainly by -Bdynamic
    Script,        // Linker script
    Namespec,      // Used for -l: and -l
    ArchiveMember, // If the input is an archive member
    Internal,      // Internal inputs.
    Default
  };

  explicit Input(std::string Name, DiagnosticEngine *DiagEngine,
                 InputType T = Input::Default);

  explicit Input(std::string Name, const Attribute &PAttr,
                 DiagnosticEngine *DiagEngine, InputType T = Input::Default);

  virtual ~Input();

  static bool classof(const Input *I) { return true; }

  /// Return a user-facing text representation of input type.
  static llvm::StringRef toString(InputType);

  /// Expand '=' or '$SYSROOT' prefix in the path using the configured sysroot.
  /// Returns the expanded path, or the original if no marker is present.
  /// If a marker is present but no sysroot is configured, the marker is
  /// stripped. Emits verbose_sysroot_expansion diagnostic when expansion
  /// occurs.
  static std::string expandSysrootMarkers(llvm::StringRef Name,
                                          const SearchDirs &PSearchDirs,
                                          DiagnosticEngine &DiagEngine);

  /// getFileName returns the FileName passed to the driver otherwise.
  const std::string getFileName() const { return FileName; }

  /// getName for the Input class returns the FileName
  /// getOriginalFileName returns the name before any --remap-inputs was
  /// applied.
  const std::string &getOriginalFileName() const { return OriginalFileName; }

  bool wasRemapped() const { return !OriginalFileName.empty(); }

  /// getName for the Input class returns the FileName
  const std::string getName() const { return Name; }

  const sys::fs::Path &getResolvedPath() const { return *ResolvedPath; }

  void setResolvedPath(std::string Path) { ResolvedPath = Path; }

  /// Must only be used for inputs that are not resolved by resolvePath.
  void setRuleMatchingPathAndHash(llvm::StringRef Path) {
    RuleMatchingPath = Path;
    RuleMatchingPathHash = computeFilePathHash(RuleMatchingPath);
  }

  const std::string &getRuleMatchingPath() const { return RuleMatchingPath; }

  uint64_t getRuleMatchingPathHash() const { return RuleMatchingPathHash; }

  void setMemberNameHash(uint64_t Hash) { MemberNameHash = Hash; }

  /// Set the parent script file for inputs from INPUT/GROUP commands.
  void setParentScriptFile(InputFile *File) { ParentScriptFile = File; }

  /// Get the parent script file.
  InputFile *getParentScriptFile() const { return ParentScriptFile; }

  uint32_t getInputOrdinal() { return InputOrdinal; }

  Attribute &getAttribute() { return Attr; }

  uint64_t getSize() const { return (MemArea ? MemArea->size() : 0); }

  // -----  memory area  ----- //
  void setMemArea(MemoryArea *PMemArea) { MemArea = PMemArea; }

  MemoryArea *getMemArea() const { return MemArea; }

  llvm::StringRef getFileContents() const;

  llvm::MemoryBufferRef getMemoryBufferRef() const {
    return MemArea->getMemoryBufferRef();
  }

  virtual std::string decoratedPath(bool ShowAbsolute = false) const {
    // FIXME: We do not need to do llvm::Twine(...).str() because
    // getFullPath() and native() already returns std::string.
    if (ShowAbsolute)
      return llvm::Twine(getResolvedPath().getFullPath()).str();
    return llvm::Twine(getResolvedPath().getNativePath()).str();
  }

  virtual std::string
  getDecoratedRelativePath(const std::string &Basepath) const;

  // Returns Object File Name.
  virtual std::pair<std::string, std::string>
  decoratedPathPair(bool ShowAbsolute = false) const {
    if (ShowAbsolute)
      return std::make_pair(getResolvedPath().getFullPath(), "");
    return std::make_pair(getResolvedPath().getNativePath(), "");
  }

  uint64_t getResolvedPathHash() const {
    return computeFilePathHash(ResolvedPath->getNativePath());
  }

  uint64_t getArchiveMemberNameHash() const { return MemberNameHash; }

  // -----------------------Namespec support -------------------------------
  bool resolvePath(const LinkerConfig &PConfig,
                   bool PathAlreadyResolved = false);

  /// Resolve an input using mapping-file semantics.
  /// Unmapped namespecs retain normal -l search behavior.
  bool resolveMappedPath(const LinkerConfig &Config);

  bool resolvePathMappingFile(const LinkerConfig &PConfig,
                              const std::string &MappingKey);

  /// -------------------------Input Type ---------------------------
  void setInputType(Input::InputType T) { Type = T; }

  InputType getInputType() const { return Type; }

  bool isInternal() const { return Type == Internal; }

  /// True for the synthetic script input created for a --defsym assignment.
  void setIsDefSym() { IsDefSym = true; }

  bool isDefSym() const { return IsDefSym; }

  /// -------------------------InputFile support---------------------
  InputFile *getInputFile() const {
    if (!IF)
      return nullptr;
    return IF;
  }

  void setInputFile(InputFile *Inp);

  void overrideInputFile(InputFile *Inp);

  /// -------------------------Helper functions ---------------------
  bool isArchiveMember() const { return Type == ArchiveMember; }

  bool isNamespec() const { return Type == Namespec; }

  void setName(std::string N) { Name = N; }

  static llvm::hash_code computeFilePathHash(llvm::StringRef FilePath);

  /// If MemoryArea is previously allocated for filepath, then return it;
  /// Otherwise returns nullptr.
  static MemoryArea *getMemoryAreaForPath(const std::string &Filepath,
                                          DiagnosticEngine *DiagEngine);

  static MemoryArea *
  createMemoryArea(const std::string &Filepath, DiagnosticEngine *DiagEngine,
                   const ReproduceTarReader *TarReader = nullptr);

  static void cacheMemoryAreaForPath(const std::string &Filepath,
                                     MemoryArea *Area);

private:
  // Check if a path is valid and emit any errors
  bool isPathValid(const std::string &Path) const;

  // Return true if sysroot should be prepended for a Script-typed input whose
  // filename starts with '/'. This is used for INPUT/GROUP entries coming from
  // a linker script: sysroot is applied only when the parent script is within
  // the sysroot directory.
  bool shouldPrependSysrootToScriptInput(const LinkerConfig &Config) const;

protected:
  InputFile *IF = nullptr;
  MemoryArea *MemArea = nullptr;
  std::string FileName;                      // Filename as what is passed to
                                             //   the linker
  std::string Name;                          // Resolved Name or
  std::string OriginalFileName;              // FileName before --remap-inputs
                                             // Member Name or the SONAME.
  std::optional<sys::fs::Path> ResolvedPath; // Resolved path.
  /// The path that is used for linker script rule-matching.
  /// - for general input files specified on the command-line, it is the path as
  ///   it is.
  //  - for namespec input files specified on the command-line, it is the
  ///   resolved path obtained from searching the input in -L directories.
  /// - the sysroot marker, if present, is expanded to the sysoot
  /// - chroot path is not added in the rule-matching path.
  std::string RuleMatchingPath;
  Attribute Attr;                            // Attribute
  uint32_t InputOrdinal = 0;
  uint64_t RuleMatchingPathHash = 0;
  uint64_t MemberNameHash = 0;
  InputType Type = Default; // The type of input file.
  bool TraceMe = false;
  bool IsDefSym = false;
  DiagnosticEngine *DiagEngine = nullptr;
  InputFile *ParentScriptFile = nullptr; // Parent script for INPUT/GROUP inputs.

  /// Keeps track of already created MemoryAreas.
  ///
  /// It is used to reuse Inputs' MemoryArea when an input file is repeated in
  /// the link command-line.
  static std::unordered_map<std::string, MemoryArea *>
      ResolvedPathToMemoryAreaMap;
};

} // namespace eld

#endif
