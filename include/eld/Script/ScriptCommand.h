//===- ScriptCommand.h-----------------------------------------------------===//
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

#ifndef ELD_SCRIPT_SCRIPTCOMMAND_H
#define ELD_SCRIPT_SCRIPTCOMMAND_H

#include "eld/PluginAPI/Expected.h"
#include "llvm/Support/raw_ostream.h"
#include <string>

namespace eld {

class LinkerConfig;
class Module;
class InputFile;

/** \class ScriptCommand
 *  \brief This class defines the interfaces to a script command.
 */
class ScriptCommand {
public:
  enum Kind {
    ASSERT,
    ASSIGNMENT,
    ENTER_SCOPE,
    EXIT_SCOPE,
    ENTRY,
    EXTERN,
    GROUP,
    INCLUDE,
    INPUT,
    INPUT_SECT_DESC,
    NOCROSSREFS,
    OUTPUT,
    OUTPUT_ARCH,
    OUTPUT_FORMAT,
    OUTPUT_SECT_DESC,
    OUTPUT_SECT_DATA,
    PHDR_DESC,
    PHDRS,
    PLUGIN,
    SEARCH_DIR,
    SECTIONS,
    MEMORY,
    MEMORY_DESC,
    REGION_ALIAS
  };

  ScriptCommand(Kind CommandType) : CommandKind(CommandType) {}

  virtual ~ScriptCommand() = default;

  virtual void dump(llvm::raw_ostream &Outs) const = 0;

  virtual void dumpMap(llvm::raw_ostream &Out, bool Color = false,
                       bool EndWithNewLine = true, bool WithValues = false,
                       bool AddIndent = true) const;

  virtual void dumpOnlyThis(llvm::raw_ostream &Outs) const {
    doIndent(Outs);
    dump(Outs);
  }

  virtual eld::Expected<void> activate(Module &, LinkerConfig &Config) = 0;

  eld::Expected<void> activateOnce(Module &Mod, LinkerConfig &Config);

  Kind getKind() const { return CommandKind; }

  bool isActivated() const { return Activated; }

  /// ----------------- Extra Informative Context --------------
  void setInputFileInContext(InputFile *File) { ContextFile = File; }

  void setLineNumberInContext(size_t Line) { LineNumber = Line; }

  bool hasInputFileInContext() const {
    return getInputFileInContext() != nullptr;
  }

  InputFile *getInputFileInContext() const { return ContextFile; }

  bool hasLineNumberInContext() const { return LineNumber.has_value(); }

  size_t getLineNumberInContext() const { return *LineNumber; }

  std::string getContext() const;

  /// getContext(), with ":<line>" appended when a line number is known.
  std::string getContextWithLineNumber() const;

  /// -------------------- Parent Information --------------------
  virtual uint32_t getDepth() const;

  void setParent(ScriptCommand *Parent) { ParentCommand = Parent; }

  ScriptCommand *getParent() const { return ParentCommand; }

  void doIndent(llvm::raw_ostream &Outs) const;

  /// ------------------Helper functions---------------------------

  bool isAssert() const { return getKind() == ASSERT; }

  bool isAssignment() const { return getKind() == ASSIGNMENT; }

  bool isEnterScope() const { return getKind() == ENTER_SCOPE; }

  bool isExitScope() const { return getKind() == EXIT_SCOPE; }

  bool isEntry() const { return getKind() == ENTRY; }

  bool isExtern() const { return getKind() == EXTERN; }

  bool isGroup() const { return getKind() == GROUP; }

  bool isInput() const { return getKind() == INPUT; }

  bool isRuleContainer() const { return getKind() == INPUT_SECT_DESC; }

  bool isNoCrossRefs() const { return getKind() == NOCROSSREFS; }

  bool isOutput() const { return getKind() == OUTPUT; }

  bool isOutputArch() const { return getKind() == OUTPUT_ARCH; }

  bool isOutputFormat() const { return getKind() == OUTPUT_FORMAT; }

  bool isOutputSectionDescription() const {
    return getKind() == OUTPUT_SECT_DESC;
  }

  bool isPhdrDesc() const { return getKind() == PHDR_DESC; }

  bool isPhdrs() const { return getKind() == PHDRS; }

  bool isPlugin() const { return getKind() == PLUGIN; }

  bool isSearchDir() const { return getKind() == SEARCH_DIR; }

  bool isSections() const { return getKind() == SECTIONS; }

  bool isMemoryDesc() const { return getKind() == MEMORY_DESC; }

  virtual void pushBack(ScriptCommand *) {}

private:
  Kind CommandKind;
  bool Activated = false;
  InputFile *ContextFile = nullptr;
  std::optional<size_t> LineNumber;
  ScriptCommand *ParentCommand = nullptr;
};

} // namespace eld

#endif
