//===- VersionScript.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/VersionScript.h"
#include "eld/Script/ScriptSymbol.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/SymbolContainer.h"
#include "eld/Support/Memory.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/SymbolResolver/NamePool.h"
#endif

using namespace eld;

// -----------------------VersionScript -------------------------------
VersionScript::VersionScript(InputFile *Inp) : SourceFile(Inp) {}

VersionScriptNode *VersionScript::createVersionScriptNode() {
  CurrentNode = eld::make<VersionScriptNode>(*this);
  VersionScriptNodes.push_back(CurrentNode);
  return CurrentNode;
}

void VersionScript::setExternLanguage(eld::StrToken *Language) {
  CurrentNode->setExternLanguage(Language);
}

void VersionScript::resetExternLanguage() {
  CurrentNode->resetExternLanguage();
}

void VersionScript::addSymbol(eld::ScriptSymbol *S) {
  CurrentNode->addSymbol(S);
}

void VersionScript::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  if (VersionScriptNodes.empty() || !SourceFile)
    return;
  Ostream << "\nVersion Script file\n";
  Ostream << GetDecoratedPath(SourceFile->getInput());
  for (const VersionScriptNode *VersionNodes : VersionScriptNodes)
    VersionNodes->dump(Ostream, GetDecoratedPath);
}

// -----------------------VersionScriptNode -------------------------------
VersionScriptNode::VersionScriptNode(const VersionScript &VersionScript)
    : VS(VersionScript) {}

VersionScriptBlock *VersionScriptNode::switchToGlobal() {
  if (LocalBlock && !GlobalBlock) {
    HasParseError = true;
    return nullptr;
  }
  if (hasError())
    return nullptr;
  if (GlobalBlock)
    return CurrentBlock = GlobalBlock;
  GlobalBlock = eld::make<GlobalVersionScriptBlock>(this);
  CurrentBlock = GlobalBlock;
  return GlobalBlock;
}

void VersionScriptNode::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  if (!isAnonymous()) {
    Ostream << "\nVersion node: " << getName();
    if (hasDependency())
      Ostream << "\nDependency: " << getDependency();
  }
  if (GlobalBlock)
    GlobalBlock->dump(Ostream, GetDecoratedPath);
  if (LocalBlock)
    LocalBlock->dump(Ostream, GetDecoratedPath);
}

VersionScriptBlock *VersionScriptNode::switchToLocal() {
  if (LocalBlock)
    return CurrentBlock = LocalBlock;
  LocalBlock = eld::make<LocalVersionScriptBlock>(this);
  CurrentBlock = LocalBlock;
  return LocalBlock;
}

void VersionScriptNode::addSymbol(eld::ScriptSymbol *S) {
  if (hasError())
    return;
  if (!CurrentBlock)
    switchToGlobal();
  CurrentBlock->addSymbol(S, VersionScriptLanguage);
  S->activate();
}

bool VersionScriptNode::isAnonymous() const { return (Name == nullptr); }

bool VersionScriptNode::hasDependency() const {
  return (DependencyToken != nullptr);
}
// --------------------------------VersionScriptBlock -------------------

void VersionScriptBlock::addSymbol(eld::ScriptSymbol *S,
                                   eld::StrToken *Language) {
  if (!Language) {
    VersionSymbol *V =
        eld::make<VersionSymbol>(VersionSymbol::VersionSymbolKind::Simple, S);
    V->setBlock(this);
    ThisSymbols.push_back(V);
    return;
  }
  VersionSymbol *V = eld::make<VersionSymbol>(
      VersionSymbol::VersionSymbolKind::Extern, S, Language);
  V->setBlock(this);
  ThisSymbols.push_back(V);
}

void VersionScriptBlock::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  for (VersionSymbol *Sym : ThisSymbols)
    Sym->dump(Ostream, GetDecoratedPath);
}
// -----------------------GlobalVersionScriptBlock --------------------------
void GlobalVersionScriptBlock::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  Ostream << "\nGlobal:";
  VersionScriptBlock::dump(Ostream, GetDecoratedPath);
}

// -----------------------LocalVersionScriptBlock --------------------------
void LocalVersionScriptBlock::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  Ostream << "\nLocal:";
  VersionScriptBlock::dump(Ostream, GetDecoratedPath);
}

// -----------------------VersionScriptSymbol -------------------------------
bool VersionSymbol::isGlobal() const { return Block->isGlobal(); }

bool VersionSymbol::isLocal() const { return Block->isLocal(); }

bool VersionSymbol::isExternCpp() const {
  if (ScriptFileKind != Extern || !VersionScriptLanguage)
    return false;
  llvm::StringRef Lang = VersionScriptLanguage->getName();
  return Lang == "\"C++\"";
}

void VersionSymbol::dump(
    llvm::raw_ostream &Ostream,
    std::function<std::string(const Input *)> GetDecoratedPath) const {
  if (!ThisSymbol)
    return;
  Ostream << "\n#<Pattern: "
          << ThisSymbol->getSymbolContainer()->getWildcardPatternAsString()
          << ">\n";
  ThisSymbol->getSymbolContainer()->dump(Ostream, GetDecoratedPath);
}

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
bool VersionSymbol::matched(const ResolveInfo &R, const NamePool &NP,
                            llvm::StringRef DemangledName) const {
  auto *VB = getBlock();
  VersionScriptNode *VN = VB->getNode();
  if (!VN->isAnonymous()) {
    llvm::StringRef NodeVerName = VN->getName();
    llvm::StringRef SymVerName = R.getVersionName();
    bool shouldAllowUnverSymbol = true;
    if (SymVerName.empty()) {
      if (NP.findInfo(R.getName().str() + "@" + NodeVerName.str()) ||
          NP.findInfo(R.getName().str() + "@@" + NodeVerName.str()))
        shouldAllowUnverSymbol = false;
    }
    if (SymVerName.empty()) {
      if (!shouldAllowUnverSymbol)
        return false;
    } else {
      if (NodeVerName != SymVerName)
        return false;
    }
  }

  ScriptSymbol *symbolPattern = getSymbolPattern();

  if (isExternCpp())
    return symbolPattern->matches(DemangledName);

  return symbolPattern->matches(R);
}
#endif
