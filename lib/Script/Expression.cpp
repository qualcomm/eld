//===- Expression.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/Expression.h"
#include "DiagnosticEntry.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/ScriptFile.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/Utils.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/MathExtras.h"
#include <optional>

using namespace eld;

Expression::Expression(std::string Name, Type Type, Module &Module,
                       LinkerConfig &Config, uint64_t Value)
    : Name(Name), ThisType(Type), ThisConfig(Config), ThisModule(Module),
      EvaluatedValue(Value) {}

void Expression::setContext(const std::string &Context) {
  ASSERT(!Context.empty(), "Empty context for expression");
  DiagnosticContext = Context;
}

uint64_t Expression::result() const {
  return resultOrZero();
}

uint64_t Expression::resultOrZero() const {
  if (hasResult())
    return CommittedResult.value();
  return 0;
}

std::unique_ptr<plugin::DiagnosticEntry> Expression::addContextToDiagEntry(
    std::unique_ptr<plugin::DiagnosticEntry> DiagEntry,
    const std::string &Context) {
  // All messages raised from expressions must have %0 for the context, but
  // they are generated without the context.
  // I don't really like passing incomplete diag entries but this is how this
  // works now and these incomplete entries are contained inside this file. The
  // alternative would be to pass context to each and every expression during
  // creation time. I think that would require massive changes in the parser.
  std::vector<std::string> DiagArgs;
  DiagArgs.push_back(Context);
  DiagArgs.insert(DiagArgs.end(), DiagEntry->args().begin(),
                  DiagEntry->args().end());
  return std::make_unique<plugin::DiagnosticEntry>(DiagEntry->diagID(),
                                                   std::move(DiagArgs));
}

eld::Expected<uint64_t> Expression::evaluateAndReturnError() {
  // Each expression that may raise errors, should have its context set by
  // calling setContext(). A good place for this is ScriptCommand::activate().
  // This is unfortunate, but hopefully context for expressions will be set
  // during parsing.
  ASSERT(!DiagnosticContext.empty(), "Context not set for expression");
  auto Result = eval();
  if (!Result)
    return addContextToDiagEntry(std::move(Result.error()), DiagnosticContext);
  commit();
  return Result;
}

std::optional<uint64_t> Expression::evaluateAndRaiseError() {
  ASSERT(!DiagnosticContext.empty(), "Context not set for expression");
  auto Result = eval();
  if (!Result) {
    // Even if evaluation fails, set the result (to zero) as
    // we don't expect the caller to exit due to this error.
    ThisConfig.raiseDiagEntry(
        addContextToDiagEntry(std::move(Result.error()), DiagnosticContext));
    commit();
    return {};
  }
  commit();
  return Result.value();
}

eld::Expected<uint64_t> Expression::eval() {
  auto V = evalImpl();
  if (V)
    EvaluatedValue = V.value();
  return V;
}

void Expression::setContextRecursively(const std::string &Context) {
  setContext(Context);
  if (Expression *L = getLeftExpression())
    L->setContextRecursively(Context);
  if (Expression *R = getRightExpression())
    R->setContextRecursively(Context);
}

void Expression::recordSegmentStarts() {
  if (auto *Segment = llvm::dyn_cast<SegmentStart>(this)) {
    ThisConfig.getOptions().markSegmentStartUsed(Segment->getSegmentString());
    if (ThisConfig.getOptions().getSegmentAddressMap().contains(
            Segment->getSegmentString()))
      return;
  }
  if (auto *Conditional = llvm::dyn_cast<Ternary>(this))
    Conditional->getConditionalExpression()->recordSegmentStarts();
  if (Expression *Left = getLeftExpression())
    Left->recordSegmentStarts();
  if (Expression *Right = getRightExpression())
    Right->recordSegmentStarts();
}

GNULDBackend &Expression::getTargetBackend() const {
  return ThisModule.getBackend();
}

void Expression::addRefSymbolsAsUndefSymbolToNP(InputFile *IF, NamePool &NP) {
  std::unordered_set<std::string> SymbolNames;
  getSymbolNames(SymbolNames);
  for (const auto &S : SymbolNames) {
    NP.addUndefinedELFSymbol(IF, S);
  }
}

//===----------------------------------------------------------------------===//
/// Symbol Operand
Symbol::Symbol(Module &CurModule, LinkerConfig &Config, std::string PName)
    : Expression(PName, Expression::SYMBOL, CurModule, Config) {}

void Symbol::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operand
  Outs << Name;
  if (WithValues) {
    Outs << "(0x";
    Outs.write_hex(resultOrZero()) << ")";
  }
}

bool Symbol::hasDot() const {
  if (!ThisSymbol)
    ThisSymbol = ThisModule.getNamePool().findSymbol(Name);
  return ThisSymbol == ThisModule.getDotSymbol();
}

eld::Expected<uint64_t> Symbol::evalImpl() {
  if (!ThisSymbol)
    ThisSymbol = ThisModule.getNamePool().findSymbol(Name);

  if (!ThisSymbol || ThisSymbol->getResolveInfo()->isUndef() ||
      ThisSymbol->getResolveInfo()->isBitCode())
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::undefined_symbol_in_linker_script,
        std::vector<std::string>{Name});

  if (!SourceAssignment &&
      ThisSymbol->getResolveInfo()->getOutputSymbol()->getScriptDefined()) {
    auto &Backend = ThisModule.getBackend();
    const auto *A = Backend.getLatestAssignment(Name);
    if (!A)
      A = ThisModule.getAssignmentForSymbol(Name);
    SourceAssignment = A;
  }

  if (ThisSymbol->hasFragRef() && !ThisSymbol->shouldIgnore()) {
    FragmentRef *FragRef = ThisSymbol->getFragRef();
    ELFSection *Section = FragRef->getOutputELFSection();
    [[maybe_unused]] bool IsAllocSection = Section ? Section->isAlloc() : false;

    ASSERT(IsAllocSection,
           "using a symbol that points to a non allocatable section!");
    return Section->getAddr() +
           FragRef->getOutputOffset(ThisModule, ThisConfig);
  }
  if (hasDot())
    return ThisSymbol->getValue();
  if (SourceAssignment)
    return SourceAssignment->getValue();
  return ThisSymbol->getValue();
}

void Symbol::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ResolveInfo *R = ThisModule.getNamePool().findInfo(Name);
  if (R == nullptr) {
    return;
  }
  // Dont add DOT symbols.
  if (R == ThisModule.getDotSymbol()->getResolveInfo())
    return;
  Symbols.push_back(R);
}

void Symbol::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  // Dont add DOT symbols.
  if (Name == ThisModule.getDotSymbol()->getResolveInfo()->getNameData())
    return;
  SymbolTokens.insert(Name);
}

//===----------------------------------------------------------------------===//
/// Integer Operand
void Integer::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  if (ExpressionHasParenthesis)
    Outs << "(";
  // format output for operand
  Outs << "0x";
  Outs.write_hex(ExpressionValue);
  if (ExpressionHasParenthesis)
    Outs << ")";
}
eld::Expected<uint64_t> Integer::evalImpl() { return ExpressionValue; }
void Integer::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void Integer::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// BinaryOp — unified binary operator implementation
void BinaryOp::commit() {
  LeftExpression.commit();
  RightExpression.commit();
  Expression::commit();
}

void BinaryOp::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  if (ExpressionHasParenthesis)
    Outs << "(";
  switch (getType()) {
  case MAX:
    Outs << Name << "(";
    LeftExpression.dump(Outs, WithValues);
    Outs << ",";
    RightExpression.dump(Outs, WithValues);
    Outs << ")";
    break;
  default:
    if (!hasAssign()) {
      LeftExpression.dump(Outs, WithValues);
      Outs << " " << Name << " ";
    }
    RightExpression.dump(Outs, WithValues);
    break;
  }
  if (ExpressionHasParenthesis)
    Outs << ")";
}

eld::Expected<uint64_t> BinaryOp::evalImpl() {
  auto Left = LeftExpression.eval();
  if (!Left)
    return Left;
  auto Right = RightExpression.eval();
  if (!Right)
    return Right;
  uint64_t L = Left.value(), R = Right.value();
  switch (getType()) {
  case ADD:
    if (!ThisModule.getScript().getPhdrsSpecified() &&
        RightExpression.isSizeOfHeaders()) {
      if (ThisModule.getDotSymbol() &&
          ThisModule.getDotSymbol()->getValue() ==
              getTargetBackend().getImageStartVMA()) {
        getTargetBackend().setNeedEhdr();
        getTargetBackend().setNeedPhdr();
      }
    }
    return L + R;
  case SUBTRACT:
    return L - R;
  case MULTIPLY:
    return L * R;
  case DIVIDE:
    if (R == 0) {
      std::string ErrorString;
      llvm::raw_string_ostream SS(ErrorString);
      dump(SS);
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::fatal_divide_by_zero, std::vector<std::string>{SS.str()});
    }
    return L / R;
  case MODULO:
    if (R == 0) {
      std::string ErrorString;
      llvm::raw_string_ostream SS(ErrorString);
      dump(SS);
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::fatal_modulo_by_zero, std::vector<std::string>{SS.str()});
    }
    return L % R;
  case BITWISE_LS:
    return L << R;
  case BITWISE_RS:
    return L >> R;
  case LT:
    return L < R;
  case GT:
    return L > R;
  case GTE:
    return L >= R;
  case LTE:
    return L <= R;
  case EQ:
    return L == R;
  case NEQ:
    return L != R;
  case LOGICAL_AND:
    return L && R;
  case LOGICAL_OR:
    return L || R;
  case BITWISE_AND:
    return L & R;
  case BITWISE_XOR:
    return L ^ R;
  case BITWISE_OR:
    return L | R;
  case MAX:
    return L > R ? L : R;
  case MIN:
    return L < R ? L : R;
  default:
    llvm_unreachable("BinaryOp: unknown operator type");
  }
}

bool BinaryOp::hasDot() const {
  return LeftExpression.hasDot() || RightExpression.hasDot();
}

void BinaryOp::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  LeftExpression.getSymbols(Symbols);
  RightExpression.getSymbols(Symbols);
}

void BinaryOp::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  LeftExpression.getSymbolNames(SymbolTokens);
  RightExpression.getSymbolNames(SymbolTokens);
}

//===----------------------------------------------------------------------===//
/// SizeOf
SizeOf::SizeOf(Module &CurModule, LinkerConfig &Config, std::string PName)
    : Expression(PName, Expression::SIZEOF, CurModule, Config) {}
void SizeOf::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "SIZEOF(" << Name;
  if (WithValues) {
    Outs << " = 0x";
    Outs.write_hex(resultOrZero());
  }
  Outs << ")";
}
eld::Expected<uint64_t> SizeOf::evalImpl() {
  if (Name == "NEXT_SECTION") {
    if (ELFSection *Next =
            ThisModule.getScript().getNextAllocatedOutputSectionForScriptEval())
      return Next->getAddrAlign();
    return 0;
  }

  if (Name.size() && Name[0] == ':') {
    // If the name is a segment and we don't have PHDR's. SIZEOF on segment will
    // not work.
    if (!ThisModule.getScript().getPhdrsSpecified())
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::size_of_used_without_phdrs);

    // If a segment is specified, lets check the segment table for a segment
    // that exists.
    std::string SegmentName = Name.substr(1);
    if (ELFSegment *Seg = getTargetBackend().findSegment(SegmentName)) {
      getTargetBackend().setupSegmentOffset(Seg);
      getTargetBackend().setupSegment(Seg);
      getTargetBackend().clearSegmentOffset(Seg);
      return Seg->getFilesz();
    }

    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::fatal_segment_not_defined_ldscript,
        std::vector<std::string>{SegmentName});
  }
  // As the section table is populated only during PostLayout, we have to
  // go the other way around to access the section. This is because size of
  // empty
  // sections are known only after all the assignments are complete
  if (ThisSection == nullptr)
    ThisSection = ThisModule.getScript().getSectionMap().find(Name);
  if (ThisSection == nullptr)
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::undefined_symbol_in_linker_script,
        std::vector<std::string>{Name});

  // NOTE: output sections with no content or those that have been garbaged
  // collected will not be in the Module SectionTable, therefore the size
  // will automatically default to zero (from initialization)
  return ThisSection->getSize();
}

void SizeOf::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void SizeOf::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// SizeOfHeaders
SizeOfHeaders::SizeOfHeaders(Module &CurModule, LinkerConfig &Config,
                             ScriptFile *S)
    : Expression("SIZEOF_HEADERS", Expression::SIZEOF_HEADERS, CurModule,
                 Config) {
  // SIZEOF_HEADERS is an insane command. If its at the beginning of the script,
  // the BFD linker sees that there is an empty hole created before the first
  // section begins and inserts program headers and loads them. ELD tries to be
  // do a simpler implementation of the same.
  if (!S->getFirstLinkerScriptWithOutputSection())
    ThisModule.getScript().setSizeOfHeader();
}

void SizeOfHeaders::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "SIZEOF_HEADERS";
  if (WithValues) {
    Outs << "("
         << " = 0x";
    Outs.write_hex(resultOrZero()) << ")";
  }
}

eld::Expected<uint64_t> SizeOfHeaders::evalImpl() {
  uint64_t Offset = 0;
  std::vector<ELFSection *> Sections;
  if (!getTargetBackend().isEhdrNeeded())
    Sections.push_back(getTargetBackend().getEhdr());
  if (!getTargetBackend().isPhdrNeeded())
    Sections.push_back(getTargetBackend().getPhdr());
  for (auto &S : Sections) {
    if (!S)
      continue;
    Offset = Offset + S->getSize();
  }
  return Offset;
}

void SizeOfHeaders::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void SizeOfHeaders::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// Addr
void Addr::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "ADDR(\"" << Name;
  if (WithValues) {
    Outs << " = 0x";
    Outs.write_hex(resultOrZero());
  }
  Outs << "\")";
}
eld::Expected<uint64_t> Addr::evalImpl() {
  // As the section table is populated only during PostLayout, we have to
  // go the other way around to access the section. This is because size of
  // empty
  // sections are known only after all the assignments are complete
  if (ThisSection == nullptr)
    ThisSection = ThisModule.getScript().getSectionMap().find(Name);
  if (ThisSection == nullptr)
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::undefined_symbol_in_linker_script,
        std::vector<std::string>{Name});
  if (!ThisSection->hasVMA())
    ThisConfig.raise(Diag::warn_forward_reference) << DiagnosticContext << Name;
  // evaluate sub expression
  return ThisSection->getAddr();
}

void Addr::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void Addr::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// LoadAddr
LoadAddr::LoadAddr(Module &Module, LinkerConfig &Config, std::string Name)
    : Expression(Name, Expression::LOADADDR, Module, Config) {
  ForwardReference = !Module.findInOutputSectionDescNameSet(Name);
}

void LoadAddr::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "LOADADDR(" << Name;
  if (WithValues) {
    Outs << " = 0x";
    Outs.write_hex(resultOrZero());
  }
  Outs << ")";
}
eld::Expected<uint64_t> LoadAddr::evalImpl() {
  // As the section table is populated only during PostLayout, we have to
  // go the other way around to access the section. This is because size of
  // empty
  // sections are known only after all the assignments are complete
  if (ThisSection == nullptr)
    ThisSection = ThisModule.getScript().getSectionMap().find(Name);
  if (ThisSection == nullptr)
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::undefined_symbol_in_linker_script,
        std::vector<std::string>{Name});
  if (ForwardReference && ThisConfig.showBadDotAssignmentWarnings())
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::warn_forward_reference, std::vector<std::string>{Name});
  // evaluate sub expression
  return ThisSection->getPAddr();
}
void LoadAddr::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void LoadAddr::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}
//===----------------------------------------------------------------------===//
/// OffsetOf
void OffsetOf::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "OFFSETOF(" << Name;
  if (WithValues) {
    Outs << " = 0x";
    Outs.write_hex(resultOrZero());
  }
}
eld::Expected<uint64_t> OffsetOf::evalImpl() {
  // As the section table is populated only during PostLayout, we have to
  // go the other way around to access the section. This is because size of
  // empty
  // sections are known only after all the assignments are complete
  if (ThisSection == nullptr)
    ThisSection = ThisModule.getScript().getSectionMap().find(Name);
  assert(ThisSection != nullptr);
  // evaluate sub expression
  if (ThisSection->hasOffset())
    return ThisSection->getOffset();
  return 0;
}
void OffsetOf::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void OffsetOf::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// Ternary
void Ternary::commit() {
  ConditionExpression.commit();
  LeftExpression.commit();
  RightExpression.commit();
  Expression::commit();
}
void Ternary::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  if (ExpressionHasParenthesis)
    Outs << "(";
  ConditionExpression.dump(Outs, WithValues);
  Outs << " ? ";
  LeftExpression.dump(Outs, WithValues);
  Outs << " : ";
  RightExpression.dump(Outs, WithValues);
  if (ExpressionHasParenthesis)
    Outs << ")";
}
eld::Expected<uint64_t> Ternary::evalImpl() {
  auto Cond = ConditionExpression.eval();
  if (!Cond)
    return Cond;
  return Cond.value() ? LeftExpression.eval() : RightExpression.eval();
}

void Ternary::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ConditionExpression.getSymbols(Symbols);
  // FIXME: Ideally, one of the LeftExpression / RightExpression should
  // be selected depending upon the ConditionExpression evaluation. However,
  // we need to add undefined symbols before the expressions are ready to be
  // evaluated. It is safer to add an extra (redundant) symbol as compared to
  // not adding a required symbol, as the latter can cause incorrect
  // garbage-collection -- that is garbage-collecting a required symbol.
  LeftExpression.getSymbols(Symbols);
  RightExpression.getSymbols(Symbols);
}

void Ternary::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ConditionExpression.getSymbolNames(SymbolTokens);
  // FIXME: Ideally, one of the LeftExpression / RightExpression should
  // be selected depending upon the ConditionExpression evaluation. However,
  // we need to add undefined symbols before the expressions are ready to be
  // evaluated. It is safer to add an extra (redundant) symbol as compared to
  // not adding a required symbol, as the later can cause an undefined reference
  // error.
  LeftExpression.getSymbolNames(SymbolTokens);
  RightExpression.getSymbolNames(SymbolTokens);
}

bool Ternary::hasDot() const {
  return ConditionExpression.hasDot() || LeftExpression.hasDot() ||
         RightExpression.hasDot();
}

//===----------------------------------------------------------------------===//
/// AlignExpr Operator
void AlignExpr::commit() {
  ExpressionToEvaluate.commit();
  AlignmentExpression.commit();
  Expression::commit();
}
void AlignExpr::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name << "(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ", ";
  AlignmentExpression.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> AlignExpr::evalImpl() {
  // evaluate sub expressions
  auto Expr = ExpressionToEvaluate.eval();
  if (!Expr)
    return Expr;
  auto Align = AlignmentExpression.eval();
  if (!Align)
    return Align;
  uint64_t Value = Expr.value();
  uint64_t AlignValue = Align.value();
  if (!AlignValue)
    return Value;
  if (ThisConfig.showLinkerScriptWarnings() && !llvm::isPowerOf2_64(AlignValue))
    ThisConfig.raise(Diag::warn_non_power_of_2_value_to_align_builtin)
        << getContext() << utility::toHex(AlignValue);
  return llvm::alignTo(Value, AlignValue);
}

void AlignExpr::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void AlignExpr::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
  AlignmentExpression.getSymbolNames(SymbolTokens);
}

bool AlignExpr::hasDot() const {
  return ExpressionToEvaluate.hasDot() || AlignmentExpression.hasDot();
}

//===----------------------------------------------------------------------===//
/// AlignOf Operator
void AlignOf::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << "ALIGNOF(" << Name << ")";
  if (WithValues) {
    Outs << "(0x";
    Outs.write_hex(resultOrZero());
    Outs << ")";
  }
}
void AlignOf::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void AlignOf::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

eld::Expected<uint64_t> AlignOf::evalImpl() {
  if (Name == "NEXT_SECTION") {
    if (ELFSection *Next =
            ThisModule.getScript().getNextAllocatedOutputSectionForScriptEval())
      return Next->getAddrAlign();
    return 0;
  }
  // As the section table is populated only during PostLayout, we have to
  // go the other way around to access the section. This is because size of
  // empty
  // sections are known only after all the assignments are complete
  if (ThisSection == nullptr)
    ThisSection = ThisModule.getScript().getSectionMap().find(Name);
  if (!ThisSection) {
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::error_sect_invalid, std::vector<std::string>{Name});
  }
  // evaluate sub expressions
  return ThisSection->getAddrAlign();
}

//===----------------------------------------------------------------------===//
/// Absolute Operator
void Absolute::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}
void Absolute::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << "ABSOLUTE(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> Absolute::evalImpl() {
  return ExpressionToEvaluate.eval();
}
void Absolute::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void Absolute::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool Absolute::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// UnaryOp — unified unary operator implementation
void UnaryOp::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}

void UnaryOp::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << Name;
  ExpressionToEvaluate.dump(Outs, WithValues);
}

eld::Expected<uint64_t> UnaryOp::evalImpl() {
  auto Expr = ExpressionToEvaluate.eval();
  if (!Expr)
    return Expr;
  switch (getType()) {
  case COM:
    return ~Expr.value();
  case UNARYPLUS:
    return Expr.value();
  case UNARYMINUS:
    return -Expr.value();
  case UNARYNOT:
    return !Expr.value();
  default:
    llvm_unreachable("UnaryOp: unknown operator type");
  }
}

bool UnaryOp::hasDot() const { return ExpressionToEvaluate.hasDot(); }

void UnaryOp::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void UnaryOp::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}
//===----------------------------------------------------------------------===//
/// Constant Operator
void Constant::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << "CONSTANT(" << Name << ")";
}
eld::Expected<uint64_t> Constant::evalImpl() {
  // evaluate sub expressions
  switch (getType()) {
  case Expression::MAXPAGESIZE:
    return getTargetBackend().getABIPageSize();
  case Expression::COMMONPAGESIZE:
    return getTargetBackend().getCommonPageSize();
  default:
    // this can't happen because all constants are part of the syntax
    ASSERT(0, "Unexpected constant");
    return {};
  }
}
void Constant::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void Constant::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// SegmentStart Operator
void SegmentStart::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}
void SegmentStart::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << "SEGMENT_START(\"" << SegmentName << "\", ";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> SegmentStart::evalImpl() {
  if (auto Address = ThisConfig.getOptions().segmentStart(SegmentName))
    return *Address;
  return ExpressionToEvaluate.eval();
}
void SegmentStart::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  if (!ThisConfig.getOptions().getSegmentAddressMap().contains(SegmentName))
    ExpressionToEvaluate.getSymbols(Symbols);
}

void SegmentStart::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {
  if (!ThisConfig.getOptions().getSegmentAddressMap().contains(SegmentName))
    ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool SegmentStart::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// AssertCmd Operator
void AssertCmd::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();

  // NOTE: we perform the Assertion during commit so if we want to debug a
  // linker
  // script we can just evaluate it without having to worry about asserts
  // causing
  // errors during evaluation
  if (CommittedResult == 0) {
    std::string Buf;
    llvm::raw_string_ostream Os(Buf);
    dump(Os);
    ThisConfig.raise(Diag::assert_failed) << Buf;
  }
}
void AssertCmd::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name << "(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ", \"" << AssertionMessage << "\")";
}
eld::Expected<uint64_t> AssertCmd::evalImpl() {
  auto Expr = ExpressionToEvaluate.eval();
  if (!Expr)
    return Expr;
  return Expr.value() != 0;
}
void AssertCmd::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void AssertCmd::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool AssertCmd::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// PrintCmd Operator
std::string PrintCmd::unescape(llvm::StringRef S) {
  std::string Out;
  Out.reserve(S.size());
  for (size_t I = 0; I < S.size(); ++I) {
    char C = S[I];
    if (C != '\\' || I + 1 >= S.size()) {
      Out.push_back(C);
      continue;
    }
    char N = S[I + 1];
    switch (N) {
    case 'n':
      Out.push_back('\n');
      ++I;
      continue;
    case 't':
      Out.push_back('\t');
      ++I;
      continue;
    case 'r':
      Out.push_back('\r');
      ++I;
      continue;
    case '\\':
      Out.push_back('\\');
      ++I;
      continue;
    case '"':
      Out.push_back('"');
      ++I;
      continue;
    default:
      // Unknown escape sequence: keep as-is.
      Out.push_back(C);
      continue;
    }
  }
  return Out;
}

eld::Expected<std::string>
PrintCmd::formatString(llvm::StringRef Fmt,
                       llvm::ArrayRef<Expression *> Args) const {
  auto isFlag = [](char C) {
    return C == '-' || C == '+' || C == ' ' || C == '#' || C == '0';
  };

  std::string Out;
  llvm::raw_string_ostream OS(Out);

  size_t ArgIndex = 0;
  for (size_t I = 0; I < Fmt.size();) {
    if (Fmt[I] != '%') {
      OS << Fmt[I++];
      continue;
    }

    if (I + 1 < Fmt.size() && Fmt[I + 1] == '%') {
      OS << '%';
      I += 2;
      continue;
    }

    size_t Start = I;
    ++I; // skip '%'

    std::string Flags, Width, Precision;

    while (I < Fmt.size() && isFlag(Fmt[I]))
      Flags.push_back(Fmt[I++]);

    if (I < Fmt.size() && Fmt[I] == '*')
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::error_printcmd,
          std::vector<std::string>{
              "width '*' is not supported in format specifier"});
    while (I < Fmt.size() && llvm::isDigit(Fmt[I]))
      Width.push_back(Fmt[I++]);

    if (I < Fmt.size() && Fmt[I] == '.') {
      Precision.push_back(Fmt[I++]);
      if (I < Fmt.size() && Fmt[I] == '*')
        return std::make_unique<plugin::DiagnosticEntry>(
            Diag::error_printcmd,
            std::vector<std::string>{
                "precision '*' is not supported in format specifier"});
      while (I < Fmt.size() && llvm::isDigit(Fmt[I]))
        Precision.push_back(Fmt[I++]);
    }

    // Length modifiers (ignored; we normalize to 64-bit).
    if (I + 1 < Fmt.size() && Fmt.substr(I, 2) == "hh")
      I += 2;
    else if (I + 1 < Fmt.size() && Fmt.substr(I, 2) == "ll")
      I += 2;
    else if (I < Fmt.size() &&
             (Fmt[I] == 'h' || Fmt[I] == 'l' || Fmt[I] == 'j' ||
              Fmt[I] == 'z' || Fmt[I] == 't' || Fmt[I] == 'L'))
      ++I;

    if (I >= Fmt.size())
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::error_printcmd,
          std::vector<std::string>{"unterminated format specifier"});

    char Conv = Fmt[I++];

    if (ArgIndex >= Args.size())
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::error_printcmd,
          std::vector<std::string>{"not enough arguments for format string"});

    auto makeSpec = [&](char Conversion) {
      std::string Spec;
      Spec.reserve(8 + Flags.size() + Width.size() + Precision.size());
      Spec.push_back('%');
      Spec += Flags;
      Spec += Width;
      Spec += Precision;
      Spec += "ll";
      Spec.push_back(Conversion);
      return Spec;
    };

    uint64_t Val = ArgValues[ArgIndex];
    Expression *ArgExpr = Args[ArgIndex];
    ++ArgIndex;

    switch (Conv) {
    case 'd':
    case 'i': {
      std::string Spec = makeSpec(Conv);
      OS << llvm::format(Spec.c_str(), static_cast<long long>(Val));
      break;
    }
    case 'u':
    case 'o':
    case 'x':
    case 'X': {
      std::string Spec = makeSpec(Conv);
      OS << llvm::format(Spec.c_str(), static_cast<unsigned long long>(Val));
      break;
    }
    case 'c': {
      std::string Spec;
      Spec.push_back('%');
      Spec += Flags;
      Spec += Width;
      Spec += Precision;
      Spec.push_back('c');
      OS << llvm::format(Spec.c_str(), static_cast<int>(Val & 0xff));
      break;
    }
    case 's': {
      if (!ArgExpr->isSymbol())
        return std::make_unique<plugin::DiagnosticEntry>(
            Diag::error_printcmd,
            std::vector<std::string>{
                "%s argument must be a symbol expression"});
      OS << ArgExpr->getName();
      break;
    }
    default:
      return std::make_unique<plugin::DiagnosticEntry>(
          Diag::error_printcmd,
          std::vector<std::string>{
              (llvm::Twine("unsupported format conversion '%").str() + Conv +
               "' in " + Fmt.substr(Start, I - Start))
                  .str()});
    }
  }

  if (ArgIndex != Args.size())
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::error_printcmd,
        std::vector<std::string>{"too many arguments for format string"});

  return OS.str();
}

void PrintCmd::commit() {
  for (Expression *E : Arguments)
    E->commit();
  Expression::commit();
}

void PrintCmd::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << Name << "(\"" << RawFormatString << "\"";
  for (Expression *E : Arguments) {
    Outs << ", ";
    E->dump(Outs, WithValues);
  }
  Outs << ")";
}

eld::Expected<uint64_t> PrintCmd::evalImpl() {
  ArgValues.clear();
  ArgValues.reserve(Arguments.size());

  for (Expression *E : Arguments) {
    auto V = E->eval();
    if (!V)
      return V;
    ArgValues.push_back(V.value());
  }

  auto Formatted = formatString(unescape(RawFormatString), Arguments);
  if (!Formatted)
    return std::move(Formatted.error());

  llvm::outs() << Formatted.value();
  return {};
}

void PrintCmd::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  for (Expression *E : Arguments)
    E->getSymbols(Symbols);
}

void PrintCmd::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  for (Expression *E : Arguments)
    E->getSymbolNames(SymbolTokens);
}

bool PrintCmd::hasDot() const {
  for (Expression *E : Arguments) {
    if (E->hasDot())
      return true;
  }
  return false;
}

//===----------------------------------------------------------------------===//
//===----------------------------------------------------------------------===//
/// Defined Operator
void Defined::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << "DEFINED(" << Name << ")";
  if (WithValues) {
    Outs << "(0x";
    Outs.write_hex(resultOrZero());
    Outs << ")";
  }
}
eld::Expected<uint64_t> Defined::evalImpl() {
  if (CommittedResult)
    return CommittedResult.value();
  const LDSymbol *Symbol = ThisModule.getNamePool().findSymbol(Name);
  if (Symbol == nullptr)
    return 0;

  if (Symbol->getScriptDefined()) {
    if (Symbol->getScriptValueDefined())
      return 1;
    return 0;
  }
  return !Symbol->getResolveInfo()->isUndef();
}

void Defined::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void Defined::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {}

bool Defined::hasDot() const {
  LDSymbol *Symbol = ThisModule.getNamePool().findSymbol(Name);
  return Symbol == ThisModule.getDotSymbol();
}

//===----------------------------------------------------------------------===//
/// DataSegmentAlign Operator
void DataSegmentAlign::commit() {
  MaxPageSize.commit();
  CommonPageSize.commit();
  Expression::commit();
}
void DataSegmentAlign::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name << "(";
  MaxPageSize.dump(Outs, WithValues);
  Outs << ", ";
  CommonPageSize.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> DataSegmentAlign::evalImpl() {
  auto MaxPageSize = this->MaxPageSize.eval();
  if (!MaxPageSize)
    return MaxPageSize;
  auto CommonPageSize = this->CommonPageSize.eval();
  if (!CommonPageSize)
    return CommonPageSize;
  uint64_t Dot = ThisModule.getDotSymbol()->getValue();
  uint64_t Form1 = 0, Form2 = 0;

  uint64_t DotAligned = Dot;

  alignAddress(DotAligned, MaxPageSize.value());

  Form1 = DotAligned + (Dot & (MaxPageSize.value() - 1));
  Form2 = DotAligned + (Dot & (MaxPageSize.value() - CommonPageSize.value()));

  if (Form1 <= Form2)
    return Form1;
  return Form2;
}
void DataSegmentAlign::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void DataSegmentAlign::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// DataSegmentRelRoEnd Operator
void DataSegmentRelRoEnd::commit() {
  LeftExpression.commit();
  RightExpression.commit();
  CommonPageSize.commit();
  Expression::commit();
}
void DataSegmentRelRoEnd::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name << "(";
  LeftExpression.dump(Outs, WithValues);
  Outs << ", ";
  RightExpression.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> DataSegmentRelRoEnd::evalImpl() {
  auto CommonPageSize = this->CommonPageSize.eval();
  if (!CommonPageSize)
    return CommonPageSize;
  auto Expr1 = LeftExpression.eval();
  if (!Expr1)
    return Expr1;
  auto Expr2 = RightExpression.eval();
  if (!Expr2)
    return Expr2;
  uint64_t Value = Expr1.value() + Expr2.value();
  alignAddress(Value, CommonPageSize.value());
  return Value;
}
void DataSegmentRelRoEnd::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  LeftExpression.getSymbols(Symbols);
  RightExpression.getSymbols(Symbols);
}

void DataSegmentRelRoEnd::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {
  LeftExpression.getSymbolNames(SymbolTokens);
  RightExpression.getSymbolNames(SymbolTokens);
}

bool DataSegmentRelRoEnd::hasDot() const {
  return LeftExpression.hasDot() || RightExpression.hasDot();
}

//===----------------------------------------------------------------------===//
/// DataSegmentEnd Operator
void DataSegmentEnd::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}
void DataSegmentEnd::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name << "(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> DataSegmentEnd::evalImpl() {
  // evaluate sub expressions
  auto Expr = ExpressionToEvaluate.eval();
  if (!Expr)
    return Expr;
  return Expr.value() != 0; // TODO: What does this do?
}
void DataSegmentEnd::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void DataSegmentEnd::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool DataSegmentEnd::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// Fill
void Fill::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}
void Fill::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << "FILL"
       << "(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ")";
}
eld::Expected<uint64_t> Fill::evalImpl() { return ExpressionToEvaluate.eval(); }

void Fill::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void Fill::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool Fill::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// Log2Ceil operator
void Log2Ceil::commit() {
  ExpressionToEvaluate.commit();
  Expression::commit();
}
void Log2Ceil::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  // format output for operator
  Outs << Name;
  Outs << "(";
  ExpressionToEvaluate.dump(Outs, WithValues);
  Outs << ")";
}

eld::Expected<uint64_t> Log2Ceil::evalImpl() {
  auto Val = ExpressionToEvaluate.eval();
  if (!Val)
    return Val;
  return llvm::Log2_64_Ceil(std::max(Val.value(), UINT64_C(1)));
}

void Log2Ceil::getSymbols(std::vector<ResolveInfo *> &Symbols) {
  ExpressionToEvaluate.getSymbols(Symbols);
}

void Log2Ceil::getSymbolNames(std::unordered_set<std::string> &SymbolTokens) {
  ExpressionToEvaluate.getSymbolNames(SymbolTokens);
}

bool Log2Ceil::hasDot() const { return ExpressionToEvaluate.hasDot(); }

//===----------------------------------------------------------------------===//
/// QueryMemory support
QueryMemory::QueryMemory(Expression::Type Type, Module &Module,
                         LinkerConfig &Config, const std::string &Name)
    : Expression(Name, Type, Module, Config) {}

void QueryMemory::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  if (isOrigin())
    Outs << "ORIGIN(";
  else if (isLength())
    Outs << "LENGTH(";
  Outs << Name;
  Outs << ")";
}

eld::Expected<uint64_t> QueryMemory::evalImpl() {
  auto Region = ThisModule.getScript().getMemoryRegion(Name);
  if (!Region)
    return std::move(Region.error());
  if (isOrigin())
    return Region.value()->getOrigin();
  return Region.value()->getLength();
}

void QueryMemory::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void QueryMemory::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {}

//===----------------------------------------------------------------------===//
/// NullExpression support
NullExpression::NullExpression(Module &Module, LinkerConfig &Config)
    : Expression("[NULL]", Expression::Type::NULLEXPR, Module, Config) {}

void NullExpression::dump(llvm::raw_ostream &Outs, bool WithValues) const {
  Outs << Name;
}

eld::Expected<uint64_t> NullExpression::evalImpl() {
  return std::make_unique<plugin::DiagnosticEntry>(
      Diag::internal_error_null_expression, std::vector<std::string>{});
}

void NullExpression::getSymbols(std::vector<ResolveInfo *> &Symbols) {}

void NullExpression::getSymbolNames(
    std::unordered_set<std::string> &SymbolTokens) {}
