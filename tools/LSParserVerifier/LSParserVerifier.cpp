//===- LSParserVerifier.cpp------------------------------------------------===//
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

#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Diagnostics/DiagnosticInfos.h"
#include "eld/Input/Input.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Script/ScriptFile.h"
#include "eld/Script/ScriptReader.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/Support/Casting.h"
#include <cassert>
#include <cstring>
#include <memory>

class CommonTargetInfo : public eld::TargetInfo {
public:
  CommonTargetInfo(eld::LinkerConfig &Config) : eld::TargetInfo(Config) {}

  uint64_t getELFFlags() const override { return 0; }

  uint32_t machine() const override { return 0; }

  std::string getMachineStr() const override { return ""; }

  uint64_t startAddr(bool LinkerScriptHasSectionsCommand, bool IsDynExec,
                     bool LoadPhdr) const override {
    return 0;
  }
};

class CommonLDBackend : public eld::GNULDBackend {
public:
  CommonLDBackend(eld::LinkerConfig &Config, eld::Module &Module,
                  eld::TargetInfo *Info)
      : GNULDBackend(Config, Module, Info) {}

  bool finalizeTargetSymbols() override { return false; }
  eld::Relocator *getRelocator() const override { return nullptr; }
  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }
  // Currently unused for this verifier backend.
  uint64_t getTCBSize() const override { return 0; }
  bool initRelocator() override { return false; }
  void initTargetSections(eld::ObjectBuilder &Builder) override { return; }
  void initTargetSymbols() override { return; }
  size_t getRelEntrySize() override { return 0; }
  size_t getRelaEntrySize() override { return 0; }
  eld::ELFDynamic *getDynamicTable() override { return nullptr; }
  std::size_t PLTEntriesCount() const override { return 0; }
  std::size_t GOTEntriesCount() const override { return 0; }
  eld::Stub *getBranchIslandStub(eld::Relocation *Reloc,
                                 int64_t TargetValue) const override {
    return nullptr;
  }
};

class LinkerModel {
  eld::DiagnosticEngine DiagEngine{/*useColor=*/false};
  eld::LinkerConfig *Config = nullptr;
  eld::LinkerScript *LinkerScript = nullptr;
  eld::Module *Module = nullptr;
  eld::GNULDBackend *Backend = nullptr;
  CommonTargetInfo *TargetInfo = nullptr;
  eld::ScriptReader ScriptReader;
  eld::IRBuilder *Builder = nullptr;

public:
  void initialize() {
    Config = eld::make<eld::LinkerConfig>(&DiagEngine);
    std::unique_ptr<eld::DiagnosticInfos> DiagInfo =
        std::make_unique<eld::DiagnosticInfos>(*Config);
    DiagEngine.setInfoMap(std::move(DiagInfo));
    LinkerScript = eld::make<eld::LinkerScript>(*Config);
    Module = eld::make<eld::Module>(*LinkerScript, *Config,
                                    /*layoutInfo=*/nullptr);
    TargetInfo = eld::make<CommonTargetInfo>(*Config);
    Backend = eld::make<CommonLDBackend>(*Config, *Module, TargetInfo);
    Builder = eld::make<eld::IRBuilder>(*Module, *Config);
  }

  eld::LinkerScriptFile *createLinkerScriptFile(const std::string &Filename) {
    eld::Input *I = eld::make<eld::Input>(Filename, &DiagEngine);
    if (!I->resolvePath(*Config))
      return nullptr;
    eld::InputFile *IF = eld::InputFile::create(I, &DiagEngine);
    I->setInputFile(IF);
    return llvm::cast<eld::LinkerScriptFile>(IF);
  }

  eld::ScriptFile createScriptFile(const std::string &Filename) {
    eld::LinkerScriptFile *IF = createLinkerScriptFile(Filename);
    assert(IF && "IF must not be null!!");
    return eld::ScriptFile(eld::ScriptFile::LDScript, *Config, *Module, *IF,
                           Builder->getInputBuilder());
  }

  eld::LinkerConfig &getConfig() {
    assert(Config && "initialize() must run before accessing the config");
    return *Config;
  }

  eld::ScriptReader &getScriptReader() { return ScriptReader; }
};

int main(int argc, char **argv) {
  LinkerModel LinkerModel;
  LinkerModel.initialize();
  std::string Filename;
  eld::LinkerConfig &Config = LinkerModel.getConfig();
  for (int i = 1; i < argc; ++i)
    Filename = argv[i];
  eld::ScriptFile SF = LinkerModel.createScriptFile(Filename);
  bool res = LinkerModel.getScriptReader().readScript(Config, SF);
  return res == 0;
}
