//===- ELFDynObjParser.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/ELFDynObjParser.h"
#include "eld/Core/Module.h"
#include "eld/PluginAPI/DiagnosticEntry.h"
#include "eld/Readers/ELFReader.h"
#include "eld/Readers/ELFReaderBase.h"
#include "eld/Support/RegisterTimer.h"

using namespace eld;

ELFDynObjParser::ELFDynObjParser(LinkerConfig &Config, Module &LinkModule)
    : Config(Config), LinkModule(LinkModule) {}

ELFDynObjParser::~ELFDynObjParser() = default;

eld::Expected<uint16_t> ELFDynObjParser::getMachine(InputFile &Input) {
  eld::Expected<std::unique_ptr<ELFReaderBase>> expReader =
      ELFReaderBase::Create(getConfig(), getModule(), Input);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);
  std::unique_ptr<ELFReaderBase> ELFReader = std::move(expReader.value());
  return ELFReader->getMachine();
}

eld::Expected<bool> ELFDynObjParser::parseFile(InputFile &Input) {
  eld::Expected<std::unique_ptr<ELFReaderBase>> expReader =
      ELFReaderBase::Create(getConfig(), getModule(), Input);
  if (!expReader)
    return std::move(expReader.error());

  std::unique_ptr<ELFReaderBase> ELFReader = std::move(expReader.value());

  eld::Expected<bool> expCompatibility = ELFReader->isCompatible();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expCompatibility);
  if (!expCompatibility.value())
    return false;

  if (!getModule().getPluginManager().callVisitInputHook(Input))
    return false;

  eld::Expected<bool> expCheckFlags = ELFReader->checkFlags();

  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expCheckFlags);
  if (!expCheckFlags.value())
    return false;

  LayoutInfo *layoutInfo = getModule().getLayoutInfo();
  if (layoutInfo) {
    std::string flagStr = ELFReader->getFlagString();
    if (!flagStr.empty()) {
      std::string flag = "[" + std::string(flagStr) + "]";
      layoutInfo->recordInputActions(LayoutInfo::Load, Input.getInput(), flag);
    }
  }

  eld::Expected<bool> expReadHeaders = readSectionHeaders(*ELFReader);
  if (!expReadHeaders.has_value() || !expReadHeaders.value())
    return expReadHeaders;

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  eld::Expected<void> expReadSections = ELFReader->readSections();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSections);
#endif

  eld::Expected<bool> expReadSymbols = readSymbols(*ELFReader);
  if (!expReadSymbols || !expReadSymbols.value())
    return expReadSymbols;
  return true;
}

eld::Expected<bool>
ELFDynObjParser::readSectionHeaders(ELFReaderBase &ELFReader) {
  if (getModule().isPostLTOPhase())
    return true;

  return ELFReader.readSectionHeaders();
}

eld::Expected<bool> ELFDynObjParser::readSymbols(ELFReaderBase &ELFReader) {
  eld::RegisterTimer Timer("Read symbols from shared libraries",
                           "Symbol Resolution",
                           getConfig().getOptions().printTimingStats());
  InputFile *Input = ELFReader.getInputFile();
  if (getModule().getPrinter()->traceFiles())
    getConfig().raise(Diag::trace_file) << Input->getInput()->decoratedPath();

  eld::Expected<bool> expCreateSyms = ELFReader.readSymbols();
  if (!expCreateSyms.has_value() || !expCreateSyms.value())
    return expCreateSyms;
  ELFReader.setSymbolsAliasInfo();
  return true;
}
