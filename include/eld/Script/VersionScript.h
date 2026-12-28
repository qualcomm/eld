//===- VersionScript.h-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_SCRIPT_VERSIONSCRIPT_H
#define ELD_SCRIPT_VERSIONSCRIPT_H

#include "eld/Script/ScriptSymbol.h"
#include "llvm/ADT/StringRef.h"
#include <string>
namespace eld {
class StrToken;
class InputFile;
class VersionScriptBlock;
class VersionScriptNode;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
class NamePool;
#endif

/*
There are fundamentally the following classes used to model version
scripts :-

- VersionSymbol (represents a versioned symbol)
- VersionScriptBlock (the versioned symbol is housed in a block)
  - LocalVersionScriptBlock
  - GlobalVersionScriptBlock
- VersionScriptNode (Version Script Node houses a local and a global block)
- VersionScript (Houses version script nodes)
*/

class VersionSymbol {
public:
  typedef enum : uint8_t { Simple, Extern } VersionSymbolKind;

public:
  explicit VersionSymbol(VersionSymbolKind K, ScriptSymbol *P)
      : ScriptFileKind(K), ThisSymbol(P) {}

  explicit VersionSymbol(VersionSymbolKind K, ScriptSymbol *P,
                         eld::StrToken *Language)
      : ScriptFileKind(K), ThisSymbol(P), VersionScriptLanguage(Language) {}

  void setBlock(VersionScriptBlock *B) { Block = B; }

  VersionScriptBlock *getBlock() const { return Block; }

  ScriptSymbol *getSymbolPattern() const { return ThisSymbol; }

  bool isGlobal() const;

  bool isLocal() const;

  void dump(llvm::raw_ostream &Ostream,
            std::function<std::string(const Input *)> GetDecoratedPath) const;

  /// Returns true if this is an extern "C++" symbol pattern.
  bool isExternCpp() const;

  /// Returns true if the symbol R matches the version symbol.
  ///
  /// A symbol R matches the version symbol when both the conditions are
  /// satisfied:
  /// - The symbol version name is the same as the version node.
  /// - The symbol non-versioned name matches the version symbol pattern.
  ///
  /// There is an exception to this rule. When a symbol does not have any
  /// versioned names, for example, there is foo, but no foo@V1 or foo@@V1
  /// is present in the link. In this case, the symbol version name
  /// does not need to match the version node. It is sufficient that
  /// the symbol non-versioned name matches the version symbol pattern.
  ///
  /// For extern "C++" symbols, the pattern is matched against the demangled
  /// name of the symbol.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  bool matched(const ResolveInfo &R, const NamePool &NP,
               llvm::StringRef DemangledName) const;
#endif

protected:
  VersionSymbolKind ScriptFileKind;
  ScriptSymbol *ThisSymbol = nullptr;
  eld::StrToken *VersionScriptLanguage = nullptr;
  eld::VersionScriptBlock *Block = nullptr;
};

class VersionScriptBlock {
public:
  typedef enum : uint8_t {
    Local,
    Global,
  } BlockKind;

public:
  VersionScriptBlock(BlockKind K, class VersionScriptNode *N)
      : ScriptFileKind(K), Node(N) {}

  void addSymbol(eld::ScriptSymbol *S, eld::StrToken *Language);

  bool isLocal() const { return ScriptFileKind == Local; }

  bool isGlobal() const { return ScriptFileKind == Global; }

  void setNode(VersionScriptNode *N) { Node = N; }

  VersionScriptNode *getNode() const { return Node; }

  const std::vector<VersionSymbol *> &getSymbols() const { return ThisSymbols; }

  std::vector<VersionSymbol *> &getSymbols() { return ThisSymbols; }

  virtual void
  dump(llvm::raw_ostream &Ostream,
       std::function<std::string(const Input *)> GetDecoratedPath) const;

  virtual ~VersionScriptBlock() {}

protected:
  std::vector<VersionSymbol *> ThisSymbols;
  VersionScriptBlock::BlockKind ScriptFileKind = Global;
  VersionScriptNode *Node = nullptr;
};

class LocalVersionScriptBlock : public VersionScriptBlock {
public:
  LocalVersionScriptBlock(class VersionScriptNode *N)
      : VersionScriptBlock(VersionScriptBlock::BlockKind::Local, N) {}
  void dump(llvm::raw_ostream &Ostream,
            std::function<std::string(const Input *)> GetDecoratedPath)
      const override;
};

class GlobalVersionScriptBlock : public VersionScriptBlock {
public:
  GlobalVersionScriptBlock(class VersionScriptNode *N)
      : VersionScriptBlock(VersionScriptBlock::BlockKind::Global, N) {}
  void dump(llvm::raw_ostream &Ostream,
            std::function<std::string(const Input *)> GetDecoratedPath)
      const override;
};

class VersionScript;

class VersionScriptNode {
public:
  VersionScriptNode(const VersionScript &);

  VersionScriptBlock *switchToGlobal();

  VersionScriptBlock *switchToLocal();

  VersionScriptBlock *getCurrentBlock() const { return CurrentBlock; }

  void setExternLanguage(eld::StrToken *Language) {
    VersionScriptLanguage = Language;
  }

  void resetExternLanguage() { VersionScriptLanguage = nullptr; }

  void addSymbol(eld::ScriptSymbol *S);

  void setName(eld::StrToken *Name) { this->Name = Name; }

  llvm::StringRef getName() const { return Name->getName(); }

  void setDependency(eld::StrToken *Dependency) {
    DependencyToken = Dependency;
  }

  llvm::StringRef getDependency() const {
    return DependencyToken ? DependencyToken->getName() : llvm::StringRef();
  }

  VersionScriptBlock *getLocalBlock() const { return LocalBlock; }

  VersionScriptBlock *getGlobalBlock() const { return GlobalBlock; }

  bool isAnonymous() const;

  bool hasDependency() const;

  bool hasError() const { return HasParseError; }

  void dump(llvm::raw_ostream &Ostream,
            std::function<std::string(const Input *)> GetDecoratedPath) const;

  const VersionScript &getVersionScript() const { return VS; }

private:
  VersionScriptBlock *LocalBlock = nullptr;
  VersionScriptBlock *GlobalBlock = nullptr;
  VersionScriptBlock *CurrentBlock = nullptr;
  eld::StrToken *VersionScriptLanguage = nullptr;
  eld::StrToken *Name = nullptr;
  eld::StrToken *DependencyToken = nullptr;
  bool HasParseError = false;
  const VersionScript &VS;
};

class VersionScript {
public:
  VersionScript(InputFile *Inp);

  VersionScriptNode *createVersionScriptNode();

  void addSymbol(eld::ScriptSymbol *S);

  void setExternLanguage(eld::StrToken *Language);

  void resetExternLanguage();

  VersionScriptNode *getCurrentNode() const { return CurrentNode; }

  const std::vector<const VersionScriptNode *> &getNodes() const {
    return VersionScriptNodes;
  }

  InputFile *getInputFile() const { return SourceFile; }

  void dump(llvm::raw_ostream &Ostream,
            std::function<std::string(const Input *)> GetDecoratedPath) const;

private:
  InputFile *SourceFile = nullptr;
  VersionScriptNode *CurrentNode = nullptr;
  std::vector<const VersionScriptNode *> VersionScriptNodes;
};
} // namespace eld
#endif
