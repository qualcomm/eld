//===- SymbolOrderingPlugin.cpp--------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
#include "Defines.h"
#include "LinkerPlugin.h"
#include "LinkerWrapper.h"
#include "PluginADT.h"
#include "PluginVersion.h"
#include <algorithm>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

class DLL_A_EXPORT SymbolOrderingPlugin : public eld::plugin::LinkerPlugin {
public:
  SymbolOrderingPlugin() : LinkerPlugin("SymbolOrderingPlugin") {}

  void Init(const std::string &) override {
    auto Handler = [this](const std::string &,
                          const std::optional<std::string> &Value) {
      if (!Value || Value->empty()) {
        getLinker()->reportDiag(getLinker()->getErrorDiagID(
            "--symbol-ordering-file requires a non-empty file name"));
        return;
      }
      OrderingFile = *Value;
    };
    for (bool HasValue : {true, false}) {
      auto Registration = getLinker()->registerCommandLineOption(
          "--symbol-ordering-file", HasValue, Handler);
      if (!Registration) {
        getLinker()->reportDiagEntry(std::move(Registration.error()));
        return;
      }
    }
  }

  void ActBeforeSectionMerging() override {
    if (OrderingFile.empty())
      return;

    auto FilePath = getLinker()->findConfigFile(OrderingFile);
    if (!FilePath) {
      getLinker()->reportDiagEntry(std::move(FilePath.error()));
      return;
    }

    std::unordered_map<std::string, size_t> SymbolRanks;
    std::istringstream Contents(getLinker()->getFileContents(*FilePath));
    std::string Line;
    while (std::getline(Contents, Line)) {
      Line = Line.substr(0, Line.find('#'));
      size_t Begin = Line.find_first_not_of(" \t\r");
      if (Begin == std::string::npos)
        continue;
      size_t End = Line.find_last_not_of(" \t\r");
      SymbolRanks.emplace(Line.substr(Begin, End - Begin + 1),
                          SymbolRanks.size());
    }
    if (SymbolRanks.empty())
      return;

    auto Sections = getLinker()->getInputSectionsForSectionMerging();
    if (!Sections) {
      getLinker()->reportDiagEntry(std::move(Sections.error()));
      return;
    }

    const size_t UnorderedRank = std::numeric_limits<size_t>::max();
    std::unordered_map<eld::plugin::Section, size_t> SectionRanks;
    std::unordered_set<eld::plugin::InputFile> VisitedFiles;
    for (const auto &Section : *Sections)
      SectionRanks.emplace(Section, UnorderedRank);

    for (const auto &Section : *Sections) {
      auto Input = Section.getInputFile();
      if (!VisitedFiles.insert(Input).second)
        continue;
      for (const auto &Symbol : Input.getSymbols()) {
        auto SymbolRank = SymbolRanks.find(Symbol.getName());
        if (SymbolRank == SymbolRanks.end())
          continue;
        auto SectionRank = SectionRanks.find(Symbol.getChunk().getSection());
        if (SectionRank != SectionRanks.end())
          SectionRank->second =
              std::min(SectionRank->second, SymbolRank->second);
      }
    }

    auto Sorted = getLinker()->sortInputSectionsForSectionMerging(
        [&SectionRanks](const eld::plugin::Section &Left,
                        const eld::plugin::Section &Right) {
          return SectionRanks.at(Left) < SectionRanks.at(Right);
        },
        "SymbolOrderingFile: " + OrderingFile);
    if (!Sorted)
      getLinker()->reportDiagEntry(std::move(Sorted.error()));
  }

private:
  std::string OrderingFile;
};

ELD_REGISTER_PLUGIN(SymbolOrderingPlugin)
