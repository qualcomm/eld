//===- Assignment.cpp------------------------------------------------------===//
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

#include "eld/Script/Assignment.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Section.h"
#include "eld/Script/Expression.h"
#include "eld/Support/Utils.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorHandling.h"
#include <cassert>
#include <iterator>

using namespace eld;

//===----------------------------------------------------------------------===//
// Assignment
//===----------------------------------------------------------------------===//
Assignment::Assignment(Level AssignmentLevel, Type AssignmentType,
                       std::string Symbol, Expression *ScriptExpression)
    : ScriptCommand(ScriptCommand::ASSIGNMENT),
      AssignmentLevel(AssignmentLevel), ThisType(AssignmentType), Name(Symbol),
      ExpressionToEvaluate(ScriptExpression) {}

void Assignment::dump(llvm::raw_ostream &Outs) const {
  bool CloseParen = true;
  switch (getType()) {
  case HIDDEN:
    Outs << "HIDDEN(";
    break;
  case PROVIDE:
    Outs << "PROVIDE(";
    break;
  case PROVIDE_HIDDEN:
    Outs << "PROVIDE_HIDDEN(";
    break;
  default:
    CloseParen = false;
    break;
  }
  switch (getType()) {
  case DEFAULT:
  case HIDDEN:
  case PROVIDE:
  case PROVIDE_HIDDEN: {
    Outs << Name;
    Outs << " " << ExpressionToEvaluate->getAssignStr() << " ";
    break;
  }
  case FILL:
  case ASSERT:
  case PRINT:
    break;
  }
  ExpressionToEvaluate->dump(Outs, false);
  if (CloseParen)
    Outs << ")";
  Outs << ";";
  Outs << "\n";
}

void Assignment::trace(llvm::raw_ostream &Outs) const {
  switch (AssignmentLevel) {
  case Unknown:
    llvm_unreachable("assignment level must be resolved before tracing");
  case BeforeSections:
    Outs << "BEFORE_SECTIONS   >>  ";
    break;
  case AfterSections:
    Outs << "AFTER_SECTIONS    >>  ";
    break;
  case AfterInputSectDesc:
    Outs << "    INSIDE_OUTPUT_SECTION    >>  ";
    break;
  case AfterOutputSection:
    Outs << "  OUTPUT_SECTION(EPILOGUE)   >>  ";
    break;
  }
  Outs << Name << "(" << ExpressionToEvaluate->result() << ") = ";

  ExpressionToEvaluate->dump(Outs);

  Outs << ";\n";
}

void Assignment::dumpMap(llvm::raw_ostream &Ostream, bool Color,
                         bool UseNewLine, bool WithValues,
                         bool AddIndent) const {
  switch (AssignmentLevel) {
  case Unknown:
    // We should not assert here. This case can be reached when the link
    // fails/crashes during input reading and the map-file is requested.
    // llvm_unreachable("assignment level must be resolved before map dump");
  case BeforeSections:
  case AfterSections: {
    if (Color)
      Ostream.changeColor(llvm::raw_ostream::GREEN);
    break;
  }

  case AfterInputSectDesc: {
    if (Color)
      Ostream.changeColor(llvm::raw_ostream::YELLOW);
    if (AddIndent)
      Ostream << "\t";
    break;
  }

  case AfterOutputSection: {
    if (Color)
      Ostream.changeColor(llvm::raw_ostream::MAGENTA);
    break;
  }
  }
  bool CloseParen = false;
  switch (getType()) {
  case PROVIDE:
    if (!IsUsed && !WithValues)
      Ostream << "!";
    Ostream << "PROVIDE(";
    CloseParen = true;
    break;
  case PROVIDE_HIDDEN:
    if (!IsUsed && !WithValues)
      Ostream << "!";
    Ostream << "PROVIDE_HIDDEN(";
    CloseParen = true;
    break;
  default:
    break;
  }
  switch (getType()) {
  case DEFAULT:
  case HIDDEN:
  case PROVIDE:
  case PROVIDE_HIDDEN: {
    Ostream << Name;
    if (WithValues) {
      Ostream << "(0x";
      Ostream.write_hex(ExpressionToEvaluate->resultOrZero());
      Ostream << ")";
    }
    Ostream << " " << ExpressionToEvaluate->getAssignStr() << " ";
    break;
  }
  case FILL:
  case ASSERT:
  case PRINT:
    break;
  }
  ExpressionToEvaluate->dump(Ostream, WithValues);
  if (CloseParen)
    Ostream << ")";
  Ostream << ";";

  if (!WithValues && hasInputFileInContext())
    Ostream << " " << getContext();

  if (UseNewLine)
    Ostream << "\n";
  if (Color)
    Ostream.resetColor();
}

eld::Expected<void> Assignment::activate(Module &CurModule,
                                         LinkerConfig &Config) {
  LinkerScript &Script = CurModule.getScript();

  ExpressionToEvaluate->setContext(getContext());

  if (AssignmentLevel == Unknown)
    AssignmentLevel = Script.hasSeenSectionsForAssignmentLevels()
                          ? AfterSections
                          : BeforeSections;

  switch (AssignmentLevel) {
  case Unknown:
    llvm_unreachable("assignment level must be resolved before activation");
  case BeforeSections:
    break;

  case AfterSections:
  case AfterOutputSection: {
    auto *Out = Script.getSectionMap().back();
    Out->getPostOutputSectionAssignments().push_back(this);
    break;
  }

  case AfterInputSectDesc: {
    OutputSectionEntry::reference In = Script.getSectionMap().back()->back();
    In->getSymbolAssignments().push_back(this);
    break;
  }
  }
  return eld::Expected<void>();
}

void Assignment::getSymbols(std::vector<ResolveInfo *> &Symbols) const {
  ExpressionToEvaluate->getSymbols(Symbols);
}

bool Assignment::assign(Module &CurModule, const LinkerConfig &Config,
                        const ELFSection *Section) {

  if (Section && !Section->isAlloc() && isDot()) {
    Config.raise(Diag::error_dot_lhs_in_non_alloc)
        << std::string(Section->getName())
        << ELFSection::getELFPermissionsStr(Section->getFlags());
    return false;
  }

  // evaluate, commit, then get the result of the expression
  auto Result = ExpressionToEvaluate->evaluateAndRaiseError();
  if (!Result)
    return false;
  ExpressionValue = *Result;
  // Check if dot assignment creates padding > UINT32_MAX
  if (isDot() && Section) {
    LDSymbol *DotSym = CurModule.getNamePool().findSymbol(".");
    if (DotSym) {
      uint64_t CurDot = DotSym->value();
      uint64_t Diff = (ExpressionValue >= CurDot) ? ExpressionValue - CurDot
                                                  : CurDot - ExpressionValue;
      if (Diff > std::numeric_limits<uint32_t>::max()) {
        if (!CurModule.getConfig().targets().is64Bits()) {
          CurModule.getConfig().raise(Diag::error_dot_assignment_overflow)
              << getContext() << utility::toHex(Diff);
          return false;
        } else if (CurModule.getConfig().showLinkerScriptWarnings()) {
          CurModule.getConfig().raise(Diag::warn_dot_assignment_overflow)
              << getContext() << utility::toHex(Diff);
        }
      }
    }
  }

  if (!checkLinkerScript(CurModule, Config))
    return false;

  LDSymbol *Sym = CurModule.getNamePool().findSymbol(Name);
  if (Sym != nullptr) {
    ThisSymbol = Sym;
    ThisSymbol->setValue(ExpressionValue);
    ThisSymbol->setScriptValueDefined();
  }

  auto &Backend = CurModule.getBackend();
  Backend.updateLatestAssignment(Name, this);

  if (CurModule.getPrinter()->traceAssignments())
    trace(llvm::errs());
  return true;
}

bool Assignment::checkLinkerScript(Module &CurModule,
                                   const LinkerConfig &Config) {
  const bool ShowLinkerScriptWarnings = Config.showLinkerScriptWarnings();
  if (!ShowLinkerScriptWarnings)
    return true;
  std::vector<ResolveInfo *> Symbols;
  ExpressionToEvaluate->getSymbols(Symbols);
  for (auto &Sym : Symbols) {
    if (Sym->getOutputSymbol()->getScriptDefined() &&
        !CurModule.isVisitedAssignment(std::string(Sym->getNameData()))) {
      CurModule.addVisitedAssignment(Name);
      Config.raise(Diag::linker_script_var_used_before_define)
          << Sym->getNameData();
      return false;
    }
  }
  CurModule.addVisitedAssignment(Name);
  return true;
}

bool Assignment::isDot() const { return (Name.size() == 1 && Name[0] == '.'); }

std::string Assignment::getAsString(bool WithValues) const {
  std::string Str;
  llvm::raw_string_ostream SS(Str);
  dumpMap(SS, false, false, WithValues);
  return Str;
}

bool Assignment::hasDot() const {
  return isDot() || ExpressionToEvaluate->hasDot();
}

// Add undefined symbols for symbols referred by the assignment
void Assignment::processAssignment(Module &CurModule, InputFile &I) {
  CurModule.getScript().getAssignments().push_back(this);
  if (isProvideOrProvideHidden())
    return;
  for (auto &Sym : getSymbolNames()) {
    CurModule.getNamePool().addUndefinedELFSymbol(&I, Sym);
  }
}

std::unordered_set<std::string> Assignment::getSymbolNames() const {
  std::unordered_set<std::string> SymbolNames;
  ExpressionToEvaluate->getSymbolNames(SymbolNames);
  return SymbolNames;
}
