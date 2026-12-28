//===- Assignment.h--------------------------------------------------------===//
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

#ifndef ELD_SCRIPT_ASSIGNMENT_H
#define ELD_SCRIPT_ASSIGNMENT_H

#include "eld/Script/ScriptCommand.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <unordered_set>

namespace eld {

class InputFile;
class Module;
class Expression;
class ELFSection;

/** \class Assignment
 *  \brief This class defines the interfaces to assignment command.
 */

class Assignment : public ScriptCommand {
public:
  enum Level {
    Unknown,
    BeforeSections,     // Assignments before any SECTIONS command
    AfterInputSectDesc, // Assignments inside output section body (with input
                        // rules)
    AfterOutputSection, // Assignments between output sections inside SECTIONS
    AfterSections       // Assignments after SECTIONS command
  };

  enum Type { DEFAULT, HIDDEN, PROVIDE, PROVIDE_HIDDEN, FILL, ASSERT, PRINT };

public:
  Assignment(Level AssignmentLevel, Type AssignmentType, std::string Symbol,
             Expression *ScriptExpression);

  Level getLevel() const { return AssignmentLevel; }

  void setLevel(enum Level AssignmentLevel) {
    this->AssignmentLevel = AssignmentLevel;
  }

  Type getType() const { return ThisType; }

  Expression *getExpression() const { return ExpressionToEvaluate; }

  llvm::StringRef getName() const { return Name; }

  uint64_t getValue() const { return ExpressionValue; }

  void dump(llvm::raw_ostream &Outs) const override;

  void trace(llvm::raw_ostream &Outs) const;

  void dumpMap(llvm::raw_ostream &Out = llvm::outs(), bool Color = false,
               bool EndWithNewLine = true, bool WithValues = false,
               bool AddIndent = true) const override;

  std::string getAsString(bool WithValues = false) const;

  bool isDot() const;

  // Does the assignment have any dot usage ?
  bool hasDot() const;

  static bool classof(const ScriptCommand *LinkerScriptCommand) {
    return LinkerScriptCommand->getKind() == ScriptCommand::ASSIGNMENT;
  }

  eld::Expected<void> activate(Module &CurModule,
                               LinkerConfig &Config) override;

  /// assign - evaluate the rhs and assign the result to lhs.
  bool assign(Module &CurModule, const LinkerConfig &Config,
              const ELFSection *Section);

  LDSymbol *getSymbol() const { return ThisSymbol; }

  void getSymbols(std::vector<ResolveInfo *> &Symbols) const;

  /// Query functions on Assignment Kinds.
  bool isOutsideSections() const {
    return AssignmentLevel == BeforeSections ||
           AssignmentLevel == AfterSections;
  }

  bool isInsideOutputSection() const {
    return AssignmentLevel == AfterInputSectDesc;
  }

  bool isHidden() const { return ThisType == HIDDEN; }

  bool isProvide() const { return ThisType == PROVIDE; }

  bool isProvideHidden() const { return ThisType == PROVIDE_HIDDEN; }

  bool isProvideOrProvideHidden() const {
    return isProvide() || isProvideHidden();
  }

  bool isFill() const { return ThisType == FILL; }

  bool isAssert() const { return ThisType == ASSERT; }

  bool isPrint() const { return ThisType == PRINT; }

  // Retrieve the symbol names referred by the assignment expression
  std::unordered_set<std::string> getSymbolNames() const;

  // Add all undefined references from assignmnent expressions
  void processAssignment(Module &M, InputFile &I);

  // set property to check if the assignment expression is used
  void setUsed(bool Used) { IsUsed = Used; }

  bool isUsed() const { return IsUsed; }

private:
  bool checkLinkerScript(Module &CurModule, const LinkerConfig &Config);

private:
  Level AssignmentLevel;
  Type ThisType;
  uint64_t ExpressionValue = 0;
  std::string Name;
  Expression *ExpressionToEvaluate;
  LDSymbol *ThisSymbol = nullptr;
  /* Signifies if the assignment expression is evaluated */
  bool IsUsed = false;
};

} // namespace eld

#endif
