//===- LTOSymbolRegistration.cpp - LTO plugin API tests -------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "Defines.h"
#include "LinkerPlugin.h"
#include "LinkerWrapper.h"
#include "PluginADT.h"
#include "PluginVersion.h"
#include "llvm/LTO/LTO.h"
#include <climits>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace eld::plugin;

namespace {
class AdvancedLTO : public LinkerPlugin {
public:
  AdvancedLTO() : LinkerPlugin("AdvancedLTO") {}

  void Init(const std::string &Options) override {
    Mode = Options;

    auto EnableLTOLinkerScripts = [this](const std::string &Option,
                                         const std::optional<std::string> &) {
      auto Exp = getLinker()->setLTOLinkerScripts(true, Option);
      ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), Exp);
    };
    auto DisableLTOLinkerScripts = [this](const std::string &Option,
                                          const std::optional<std::string> &) {
      auto Exp = getLinker()->setLTOLinkerScripts(false, Option);
      ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), Exp);
    };

    auto ExpEnable = getLinker()->registerCommandLineOption(
        "--lto-linker-scripts", /*hasValue=*/false, EnableLTOLinkerScripts);
    ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), ExpEnable);
    auto ExpDisable = getLinker()->registerCommandLineOption(
        "--no-lto-linker-scripts", /*hasValue=*/false, DisableLTOLinkerScripts);
    ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), ExpDisable);
  }

  void VisitInput(InputFile IF) override {
    if (Mode != "before-read" || !IF.isBitcode())
      return;
    auto S = getLinker()->addSymbol(IF, "premature", Symbol::Global, Section{},
                                    Symbol::Define, Symbol::Default, 0, 0, 0);
    ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), S);
  }

  LTOModule *CreateLTOModule(BitcodeFile BCF, LTOModuleHash) override {
    Modules.push_back(std::make_unique<BitcodeFile>(BCF));
    return reinterpret_cast<LTOModule *>(Modules.back().get());
  }

  void ReadSymbols(LTOModule &M) override {
    auto &BCF = *reinterpret_cast<BitcodeFile *>(&M);
    auto Symbols = BCF.getInputFile().symbols();
    for (unsigned Index = 0; Index < Symbols.size(); ++Index) {
      const auto &Sym = Symbols[Index];
      // This plugin deliberately reports globals only, to exercise the
      // diagnostic for LTO plugins that do not support local symbols.
      if (!Sym.isGlobal())
        continue;
      std::cout << "ReadSymbols: " << Sym.getName().str() << std::endl;
      Symbol::Kind Kind =
          Sym.isUndefined() ? Symbol::Undefined : Symbol::Define;
      Symbol::Binding Binding = Sym.isWeak() ? Symbol::Weak : Symbol::Global;
      unsigned Type = Sym.isExecutable() ? 2 : 1;
      auto Add = [&]() {
        if (Mode == "legacy")
          return getLinker()->addSymbol(BCF, Sym.getName().str(), Binding,
                                        Section{}, Kind, Symbol::Default, Type,
                                        0);
        unsigned SymbolIndex = Index;
        if (Mode == "sentinel")
          SymbolIndex = UINT_MAX;
        else if (Mode == "invalid")
          SymbolIndex = UINT_MAX - 1;
        else if (Mode == "past-end")
          SymbolIndex = Symbols.size();
        return getLinker()->addSymbol(BCF, Sym.getName().str(), Binding,
                                      Section{}, Kind, Symbol::Default, Type, 0,
                                      SymbolIndex);
      };
      auto S = Add();
      ELDEXP_REPORT_AND_RETURN_VOID_IF_ERROR(getLinker(), S);
    }
  }

private:
  std::string Mode;
  std::vector<std::unique_ptr<BitcodeFile>> Modules;
};
} // namespace

ELD_REGISTER_PLUGIN(AdvancedLTO)
