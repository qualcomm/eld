//===- PluginManager.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/Plugin/PluginManager.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Input/InputFile.h"
#include "eld/Script/Plugin.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/StringUtils.h"

using namespace eld;

void PluginManager::storeUniversalPlugins() {
  UniversalPlugins = LS.getPluginForType(plugin::PluginBase::LinkerPlugin);
}

bool PluginManager::callInitHook() {
  RegisterTimer T("Init", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callInitHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::callDestroyHook() {
  RegisterTimer T("Destroy", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callDestroyHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::processPluginCommandLineOptions(GeneralOptions &Options) {
  RegisterTimer timer("PluginCommandLineOptions", "Plugins",
                      ShouldPrintTimingStats);
  const auto &unknownOptions = Options.getUnknownOptions();
  std::unordered_set<std::size_t> usedOptionIndices;
  for (Plugin *plugin : UniversalPlugins) {
    for (std::size_t optionIndex = 0; optionIndex < unknownOptions.size();
         ++optionIndex) {
      const std::string &option = unknownOptions[optionIndex];
      std::string::size_type separator = option.find("=");
      std::string name = option.substr(0, separator);
      std::optional<std::string> value;
      if (separator != std::string::npos)
        value = string::unquote(option.substr(separator + 1));
      for (const auto &optionSpec : plugin->getPluginCommandLineOptions()) {
        if (optionSpec.match(name, value)) {
          plugin->callCommandLineOptionHandler(name, value,
                                               optionSpec.OptionHandler);
          usedOptionIndices.insert(optionIndex);
          if (!DE.diagnose())
            return false;
        }
      }
    }
  }
  std::vector<std::string> unusedOptions;
  for (std::size_t index = 0; index < unknownOptions.size(); ++index) {
    if (!usedOptionIndices.count(index))
      unusedOptions.push_back(unknownOptions[index]);
  }
  Options.setUnknownOptions(unusedOptions);
  return true;
}

bool PluginManager::callVisitInputHook(InputFile &IF) {
  RegisterTimer T("VisitInput", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callVisitInputHook(IF);
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::callVisitSectionsHook(InputFile &IF) {
  RegisterTimer T("VisitSections", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callVisitSectionsHook(IF);
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::callActBeforeRuleMatchingHook() {
  RegisterTimer T("ActBeforeRuleMatching", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callActBeforeRuleMatchingHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::callVisitSymbolHook(LDSymbol *Sym, llvm::StringRef SymName,
                                        const SymbolInfo &SymInfo) {
  // This timer is explicitly disabled because of high overhead due to
  // large number of symbols.
  // RegisterTimer T("VisitSymbol", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    if (SymbolVisitors.count(P)) {
      P->callVisitSymbolHook(Sym, SymName, SymInfo);
      if (!DE.diagnose())
        return false;
    }
  }
  return true;
}

void PluginManager::addSymbolVisitor(eld::Plugin *P) {
  SymbolVisitors.insert(P);
  if (P->isTraced())
    DE.raise(Diag::trace_plugin_enable_visit_symbol) << P->getPluginName();
}

bool PluginManager::callActBeforeSectionMergingHook() {
  RegisterTimer T("ActBeforeSectionMerging", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callActBeforeSectionMergingHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}

void PluginManager::enableShowRMSectNameInDiag(LinkerConfig &Config,
                                               const eld::Plugin &P) {
  DE.raise(Diag::trace_show_RM_sect_name_in_diag) << P.getPluginName();
  Config.getOptions().enableShowRMSectNameInDiag();
}

void PluginManager::setAuxiliarySymbolNameMap(
    ObjectFile *ObjFile,
    const ObjectFile::AuxiliarySymbolNameMap &AuxSymNameMap, const Plugin *P) {
  ObjFile->setAuxiliarySymbolNameMap(AuxSymNameMap);
  AuxSymNameMapProvider[ObjFile] = P;
  if (P->isTraced())
    DE.raise(Diag::trace_set_aux_sym_name_map)
        << P->getPluginName() << ObjFile->getInput()->decoratedPath();
}

bool PluginManager::callActBeforePerformingLayoutHook() {
  RegisterTimer T("ActBeforePerformingLayout", "Plugins",
                  ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callActBeforePerformingLayoutHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}

bool PluginManager::callActBeforeWritingOutputHook() {
  RegisterTimer T("ActBeforeWritingOutput", "Plugins", ShouldPrintTimingStats);
  for (auto *P : UniversalPlugins) {
    P->callActBeforeWritingOutputHook();
    if (!DE.diagnose())
      return false;
  }
  return true;
}
