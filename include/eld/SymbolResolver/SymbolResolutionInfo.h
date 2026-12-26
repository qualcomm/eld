//===- SymbolResolutionInfo.h----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_SYMBOLRESOLVER_SYMBOLRESOLUTIONINFO_H
#define ELD_SYMBOLRESOLVER_SYMBOLRESOLUTIONINFO_H
#include "eld/SymbolResolver/SymbolInfo.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/JSON.h"
#include <optional>

namespace eld {
class Assignment;
class GeneralOptions;
class LDSymbol;
class LinkerConfig;
class Module;
class Plugin;

/// Stores information required for reporting symbol resolution.
class SymbolResolutionInfo {
public:
  SymbolResolutionInfo() = default;
  using SymbolInfoMapType = llvm::MapVector<const LDSymbol *, SymbolInfo>;

  /// Returns the (decorated) section name for a defined symbol, or an empty
  /// string when the symbol has no associated section (Undef/Abs/unknown
  /// bitcode section).
  std::string getSymbolSectionName(const LDSymbol &Symbol,
                                   const SymbolInfo &SymInfo,
                                   const GeneralOptions &Options) const;

  /// Returns the plugin that provided the symbol, or nullptr for
  /// non-plugin symbols.
  const Plugin *getSymbolPlugin(const LDSymbol *Symbol) const {
    auto Iter = SymbolToPluginMap.find(Symbol);
    return Iter == SymbolToPluginMap.end() ? nullptr : Iter->second;
  }

  /// Creates a map of bitcode symbols to the corresponding LTO-object symbols.
  /// \note This function must only be called once.
  void setupLTOObjectSymbolInfo();

  std::optional<SymbolInfo> getSymbolInfo(const LDSymbol *Symbol) const {
    auto Iter = SymbolInfoMap.find(Symbol);
    if (Iter != SymbolInfoMap.end())
      return Iter->second;
    return {};
  }

  void recordSymbolInfo(const LDSymbol *Sym, SymbolInfo SymInfo);

  const LDSymbol *
  getCorrespondingLTOObjectSymIfAny(const LDSymbol *BitcodeSymbol) const;

  void recordPluginSymbol(const LDSymbol *Sym, const Plugin *Plugin) {
    SymbolToPluginMap[Sym] = Plugin;
  }

  /// Emits the symbol resolution report as standalone JSON to \p Filename.
  /// Returns false (and raises a diagnostic) if the file cannot be written.
  bool emitSymbolResolutionReport(Module &CurModule, const LinkerConfig &Config,
                                  llvm::StringRef Filename);

private:
  /// Builds the JSON object describing a single symbol.
  llvm::json::Object buildSymbolObject(const LDSymbol &Symbol,
                                       const SymbolInfo &SymInfo,
                                       const GeneralOptions &Options,
                                       bool IsSelected) const;

  SymbolInfoMapType SymbolInfoMap;
  std::unordered_map<const LDSymbol *, const LDSymbol *>
      LTOObjectSymbolsByBitcodeSymbol;
  std::unordered_map<const LDSymbol *, const Plugin *> SymbolToPluginMap;
};

} // namespace eld
#endif
