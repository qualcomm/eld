//===- ScriptFile.h--------------------------------------------------------===//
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

#ifndef ELD_SCRIPT_SCRIPTFILE_H
#define ELD_SCRIPT_SCRIPTFILE_H

#include "eld/Script/Assignment.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Script/ExternCmd.h"
#include "eld/Script/FileToken.h"
#include "eld/Script/InputSectDesc.h"
#include "eld/Script/NameSpec.h"
#include "eld/Script/OutputSectData.h"
#include "eld/Script/OutputSectDesc.h"
#include "eld/Script/PhdrDesc.h"
#include "eld/Script/RegionAlias.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/VersionScript.h"
#include <stack>
#include <string>
#include <unordered_set>
#include <vector>

namespace eld {

class ExcludeFiles;
class Expression;
class InputBuilder;
class LinkerConfig;
class LinkerScriptFile;
class PhdrsCmd;
class PluginCmd;
class Module;
class OutputSectDesc;
class ScriptCommand;
class SectionsCmd;
class StringList;
class InputFile;
class VersionScript;
class MemoryCmd;
class ScriptSymbol;
class OverlayDesc;

/** \class ScriptFile
 *  \brief This class defines the interfaces to a linker script file.
 */

class ScriptFile {
public:
  enum class ScriptActivationKind { Early, Full };

  enum Kind {
    LDScript,              // -T
    ScriptExpression,      // --defsym
    PHDRS,                 // PHDR
    VersionScript,         // --version-script
    DynamicList,           // --dynamic-list
    ExcludeFile,           // EXCLUDE_FILE(...)
    ExternList,            // --extern-list
    DuplicateCodeList,     // --copy-farcalls-from-file
    NoReuseTrampolineList, // --no-reuse-trampolines-file
    Memory,                // MEMORY
    Unknown
  };

  typedef std::vector<ScriptCommand *> CommandQueue;
  typedef CommandQueue::const_iterator const_iterator;
  typedef CommandQueue::iterator iterator;
  typedef CommandQueue::const_reference const_reference;
  typedef CommandQueue::reference reference;

public:
  ScriptFile(Kind Kind, LinkerConfig &Config, Module &CurModule,
             LinkerScriptFile &Input, InputBuilder &Builder);

  ~ScriptFile();

  const_iterator begin() const { return LinkerScriptCommandQueue.begin(); }
  iterator begin() { return LinkerScriptCommandQueue.begin(); }
  const_iterator end() const { return LinkerScriptCommandQueue.end(); }
  iterator end() { return LinkerScriptCommandQueue.end(); }

  const_reference front() const { return LinkerScriptCommandQueue.front(); }
  reference front() { return LinkerScriptCommandQueue.front(); }
  const_reference back() const { return LinkerScriptCommandQueue.back(); }
  reference back() { return LinkerScriptCommandQueue.back(); }

  size_t size() const { return LinkerScriptCommandQueue.size(); }

  InputToken *findResolvedFilename(InputToken *Input);

  std::string findIncludeFile(const std::string &Filename, bool &Result,
                              bool State);

  Kind getKind() const { return ScriptFileKind; }

  bool isExternListFile() const { return ScriptFileKind == ExternList; }

  const std::string &getName() const { return Name; }
  std::string &getName() { return Name; }

  void dump(llvm::raw_ostream &Outs) const;
  eld::Expected<void> activate(Module &CurModule);
  eld::Expected<void> activate(Module &CurModule,
                               ScriptActivationKind ActivationKind);

  /// ENTRY(symbol)
  ScriptCommand *addEntryPoint(const std::string &Symbol);

  ExternCmd *addExtern(StringList &List);

  // NOCROSSREFS
  void addNoCrossRefs(StringList &List);

  /// OUTPUT_FORMAT(bfdname)
  /// OUTPUT_FORMAT(default, big, little)
  void addOutputFormatCmd(const std::string &Format);
  void addOutputFormatCmd(const std::string &DefaultFormat,
                          const std::string &BigEndianFormat,
                          const std::string &LittleEndianFormat);

  /// GROUP(file, file, ...)
  /// GROUP(file file ...)
  void addGroupCmd(StringList &Strings, const Attribute &Attribute);

  /// INPUT(file, file, ...)
  /// INPUT(file file ...)
  void addInputCmd(StringList &Strings, const Attribute &Attribute);

  /// OUTPUT(filename)
  void addOutputCmd(const std::string &FileName);

  /// SEARCH_DIR(path)
  void addSearchDirCmd(const std::string &Path);

  /// OUTPUT_ARCH(bfdarch)
  void addOutputArchCmd(const std::string &Arch);

  /// assignment
  Assignment *
  addAssignment(const std::string &Symbol, Expression *ScriptExpression,
                Assignment::Type AssignmentType = Assignment::DEFAULT);

  bool hasSectionsCommand() const;

  void enterSectionsCmd();

  void leaveSectionsCmd();

  void enterPhdrsCmd();

  void leavePhdrsCmd();

  void enterOutputSectDesc(const std::string &Name,
                           const OutputSectDesc::Prolog &Prolog);

  void leaveOutputSectDesc(const OutputSectDesc::Epilog &Epilog);

  void addInputSectDesc(InputSectDesc::Policy Policy,
                        const InputSectDesc::Spec &Spec);

  void addPhdrDesc(const PhdrSpec &Spec);

  void setAsNeeded(bool Enable = true);

  bool getAsNeeded() const { return LinkerScriptHasAsNeeded; }

  Module &getModule() { return LinkModule; }

  /* StringList */
  StringList *createStringList();
  StringList *getCurrentStringList() { return ScriptFileStringList; }

  /* ExcludeFiles */
  ExcludeFiles *createExcludeFiles();
  ExcludeFiles *getCurrentExcludeFiles() { return MPExcludeFiles; }

  /* Exclude Pattern */
  ExcludePattern *createExcludePattern(StrToken *S);

  /* WildcardPattern */
  WildcardPattern * createAndRegisterWildcardPattern(
      StrToken *S, WildcardPattern::SortPolicy P = WildcardPattern::SORT_NONE,
      ExcludeFiles *E = nullptr);

  WildcardPattern * createAndRegisterWildcardPattern(
      llvm::StringRef S,
      WildcardPattern::SortPolicy P = WildcardPattern::SORT_NONE,
      ExcludeFiles *E = nullptr);

  /* ScriptSymbol */
  ScriptSymbol *createScriptSymbol(const StrToken *S) const;

  ScriptSymbol *createScriptSymbol(llvm::StringRef S) const;

  /* Token helpers */
  StrToken *createStrToken(const std::string &);

  FileToken *createFileToken(const std::string &, bool);

  NameSpec *createNameSpecToken(const std::string &, bool);

  StrToken *createParserStr(const char *Text, size_t Length);

  StrToken *createParserStr(llvm::StringRef S);

  LinkerScriptFile &getLinkerScriptFile() { return ThisLinkerScriptFile; }

  /* Identify the first output section inside the first linker script */
  bool getFirstLinkerScriptWithOutputSection() const {
    return IsFirstLinkerScriptWithSectionCommand;
  }

  PluginCmd *addPlugin(plugin::Plugin::Type T, std::string Name, std::string R,
                       std::string O = "");

  // Support for OUTPUT_ARCH_OPTION.
  void addOutputArchOption(llvm::StringRef Option, Expression *Expr);

  void addOutputArchOptionMap(llvm::StringRef K, llvm::StringRef V);

  // Context
  void setContext(InputFile *);

  InputFile *getContext() const;

  // Adds included linkerscript to --reproduce tarball
  void addInputToTar(const std::string &Filename,
                     const std::string &ResolvedPath) const;

  // Opens scope
  ScriptCommand *enterScope();

  // Exit scope
  ScriptCommand *exitScope();

  // Parent
  void push(eld::ScriptCommand *Cmd) { ScriptCommandStack.push(Cmd); }

  void pop() {
    if (!ScriptCommandStack.size())
      return;
    ScriptCommandStack.pop();
  }

  eld::ScriptCommand *getParent() const {
    if (!ScriptCommandStack.size())
      return nullptr;
    return ScriptCommandStack.top();
  }

  void leavingOutputSectDesc();

  void popScriptStack() { ScriptFileStack.pop(); }

  // Get path of the linker script file.
  llvm::StringRef getPath() const;

  // --------------------- dynamic-list ----------------------------
  std::vector<ScriptSymbol *> *createDynamicList();

  std::vector<ScriptSymbol *> *getDynamicList() const {
    return DynamicListSymbols;
  }

  void addSymbolToDynamicList(ScriptSymbol *S);

  // --------------------- extern-list ----------------------------

  ExternCmd *createExternCmd();

  const StringList &getExternList() {
    return ScriptFileExternCommand->getExternList();
  }

  void addSymbolToExternList(StrToken *S);

  // --------------------- version-script ----------------------------
  eld::VersionScript *getVersionScript();

  eld::VersionScript *createVersionScript();

  // ------------------------ MEMORY ------------------------------------
  void addMemoryRegion(StrToken *Name, StrToken *Attributes, Expression *Origin,
                       Expression *Length);

  void leaveMemoryCmd() {}

  /// This adds support for explicit output section data keywords. They include
  /// BYTE, SHORT, LONG, QUAD, SQUAD, and ASCIZ.
  ///
  void addOutputSectData(OutputSectData::OSDKind DataKind, Expression *Expr);
  void addLinkerVersionData();

  /// This adds support for the ASCIZ output section data keyword.
  /// It emits a null-terminated ASCII string into the output section.
  void addASCIZ(std::string Str);

  // ------------------------ REGION_ALIAS ------------------------------------
  void addRegionAlias(const StrToken &Alias, const StrToken &Region);

  // -------------------------- All assignments --------------------------------
  std::vector<Assignment *> getAssignments() { return Assignments; }

  // ----------------- process assignments in link order --------
  void processAssignments();

  // ------------------------ OVERLAY ------------------------------------
  OverlayDesc *createOverlayDesc(uint32_t ID, Expression *Start, bool HasStart,
                                 bool NoCrossRefs, Expression *LMA,
                                 const OutputSectDesc::Epilog &Epilog);

  const std::vector<OverlayDesc *> &getOverlayDescs() const {
    return OverlayDescs;
  }

  WildcardPattern *findWildcardPattern(const std::string &P) {
    auto it = ScriptWildcardPatternMap.find(P);
    if (it != ScriptWildcardPatternMap.end())
      return it->second;
    return nullptr;
  }

private:
  void setCommandContext(ScriptCommand *Cmd);
  bool searchIncludeFile(llvm::StringRef Name, llvm::StringRef FileName,
                         bool UseChroot) const;

  /// Returns true if the command should be activated during early activation.
  static bool shouldEarlyActivate(const ScriptCommand *Cmd);

  /// Early-activates the command if eligible.
  eld::Expected<void> earlyActivate(Module &CurModule, ScriptCommand *Cmd);

  Kind ScriptFileKind;
  LinkerConfig &LinkConfig;
  Module &LinkModule;
  LinkerScriptFile &ThisLinkerScriptFile;
  std::string Name;
  CommandQueue LinkerScriptCommandQueue;
  bool LinkerScriptHasSectionsCommand = false;
  bool ScriptStateInSectionsCommmand = false;
  bool ScriptStateInsideOutputSection = false;
  StringList *ScriptFileStringList = nullptr;
  ExternCmd *ScriptFileExternCommand = nullptr;
  ExcludeFiles *MPExcludeFiles;
  SectionsCmd *LinkerScriptSectionsCommand = nullptr;
  PhdrsCmd *LinkerScriptPHDRSCommand = nullptr;
  OutputSectDesc *OutputSectionDescription = nullptr;
  bool LinkerScriptHasAsNeeded = false;
  bool ScriptStateInPHDRSCommand;
  static bool IsFirstLinkerScriptWithSectionCommand;
  std::unordered_map<std::string, eld::WildcardPattern *>
      ScriptWildcardPatternMap;
  std::stack<eld::ScriptCommand *> ScriptCommandStack;
  std::stack<InputFile *> ScriptFileStack;
  std::vector<ScriptSymbol *> *DynamicListSymbols = nullptr;
  bool IsLeavingOutputSectDesc = false;
  eld::VersionScript *LinkerVersionScript = nullptr;
  eld::MemoryCmd *MemoryCmd = nullptr;
  std::vector<Assignment *> Assignments;
  std::vector<OverlayDesc *> OverlayDescs;
};

} // namespace eld

#endif
