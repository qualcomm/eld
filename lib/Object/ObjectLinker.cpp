//===- ObjectLinker.cpp----------------------------------------------------===//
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
#include "eld/Object/ObjectLinker.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Driver/GnuLdDriver.h"
#include "eld/Fragment/MergeDataFragment.h"
#include "eld/GarbageCollection/GarbageCollection.h"
#include "eld/Input/BitcodeFile.h"
#include "eld/Input/ELFDynObjectFile.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/InputTree.h"
#include "eld/Input/InternalInputFile.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Input/ObjectFile.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/LayoutMap/TextLayoutPrinter.h"
#include "eld/Object/ArchiveMemberReport.h"
#include "eld/Object/GroupReader.h"
#include "eld/Object/LibReader.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/RuleContainer.h"
#include "eld/Object/SectionMap.h"
#include "eld/PluginAPI/LinkerPlugin.h"
#include "eld/PluginAPI/OutputSectionIteratorPlugin.h"
#include "eld/Readers/ArchiveParser.h"
#include "eld/Readers/BinaryFileParser.h"
#include "eld/Readers/BitcodeReader.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Readers/ELFDynObjParser.h"
#include "eld/Readers/ELFExecObjParser.h"
#include "eld/Readers/ELFRelocObjParser.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/EhFrameHdrSection.h"
#include "eld/Readers/EhFrameSection.h"
#include "eld/Readers/ObjectReader.h"
#include "eld/Readers/Relocation.h"
#include "eld/Readers/SFrameSection.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/InputSectDesc.h"
#include "eld/Script/OutputSectData.h"
#include "eld/Script/OutputSectDesc.h"
#include "eld/Script/Plugin.h"
#include "eld/Script/ScriptFile.h"
#include "eld/Script/ScriptReader.h"
#include "eld/Script/ScriptSymbol.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/VersionScript.h"
#include "eld/Support/InputTarReader.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/Support/Utils.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/NamePool.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/SymbolResolver/SymbolResolutionInfo.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/Relocator.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/CodeGen/CommandFlags.h"
#include "llvm/CodeGen/MachineOptimizationRemarkEmitter.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/Support/Caching.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/FileOutputBuffer.h"
#include "llvm/Support/LibraryOptionsContext.h"
#include "llvm/Support/MemoryBufferRef.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/ThreadPool.h"
#include "llvm/Support/raw_ostream.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <sstream>
#include <unordered_set>

using namespace llvm;
using namespace eld;
namespace {
static DiagnosticEngine *SDiagEngineForLto = nullptr;
class PrepareDiagEngineForLTO {
public:
  PrepareDiagEngineForLTO(DiagnosticEngine *DiagEngine) {
    MMutex.lock();
    SDiagEngineForLto = DiagEngine;
  }
  ~PrepareDiagEngineForLTO() {
    SDiagEngineForLto = nullptr;
    MMutex.unlock();
  }

private:
  std::mutex MMutex;
};

} // namespace

//===----------------------------------------------------------------------===//
// ObjectLinker
//===----------------------------------------------------------------------===//
ObjectLinker::ObjectLinker(LinkerConfig &Config, Module &M)
    : ThisConfig(Config), ThisModule(&M) {
  SaveTemps = ThisConfig.getOptions().getSaveTemps();
  TraceLTO = ThisConfig.getOptions().traceLTO();
}

void ObjectLinker::close() {
  // Cleanup all the temporary files created as a result of LTO.
  if (!SaveTemps) {
    for (auto &P : FilesToRemove) {
      if (!P.empty()) {
        if (TraceLTO || ThisConfig.getPrinter()->isVerbose())
          ThisConfig.raise(Diag::lto_deleting_temp_file) << P;
        llvm::sys::fs::remove(P);
      }
    }
  }
}

bool ObjectLinker::initialize() {
  MPBitcodeReader = createBitcodeReader();
  // initialize the readers and writers
  RelocObjParser = createRelocObjParser();
  DynObjReader = createDynObjReader();
  ArchiveParser = createArchiveParser();
  ExecObjParser = createELFExecObjParser();
  BinaryFileParser = createBinaryFileParser();
  // SymDef Reader.
  SymDefReader = createSymDefReader();
  GroupReader = make<eld::GroupReader>(*ThisModule, this);
  LibReader = make<eld::LibReader>(*ThisModule, this);
  ScriptReader = make<eld::ScriptReader>();
  ObjWriter = createWriter();

  // initialize Relocator
  if (isBackendInitialized())
    getTargetBackend().initRelocator();

  return true;
}

bool ObjectLinker::emitArchiveMemberReport(llvm::StringRef Filename) const {
  return eld::emitArchiveMemberReport(*this, Filename,
                                      ThisConfig.getDiagEngine());
}

/// initStdSections - initialize standard sections
bool ObjectLinker::initStdSections() {
  ObjectBuilder Builder(ThisConfig, *ThisModule);

  // initialize standard sections
  eld::Expected<void> E = getTargetBackend().initStdSections();
  if (!E) {
    ThisConfig.raiseDiagEntry(std::move(E.error()));
    return false;
  }

  // initialize dynamic sections
  if (!ThisConfig.isLinkPartial()) {
    getTargetBackend().initDynamicSections(*ThisModule->getInternalInput(
        Module::InternalInputType::DynamicSectionHeaders));
  }

  // Initialize symbol versioning sections only for dynamic artifacts when
  // enabled.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (ThisConfig.shouldBuildDynamicArtifact())
    getTargetBackend().initSymbolVersioningSections();
#endif

  // initialize target-dependent sections
  getTargetBackend().initTargetSections(Builder);

  return true;
}

bool ObjectLinker::parseLinkerScript(InputFile *Input) {
  LinkerScriptFile *LSFile = llvm::dyn_cast<eld::LinkerScriptFile>(Input);
  assert(LSFile && "Expected linker script input");

  if (LSFile->isParsed())
    return true;

  LayoutInfo *layoutInfo = ThisModule->getLayoutInfo();
  if (layoutInfo)
    layoutInfo->recordLinkerScript(
        Input->getInput()->getFileName(), /*Found=*/true,
        Input->getInput()->wasRemapped()
            ? llvm::StringRef(Input->getInput()->getOriginalFileName())
            : llvm::StringRef());

  // Hash the stable identity with the exact buffer consumed by the parser;
  // reopening the path is incorrect when mapping or replay supplies contents
  // from a different path.
  ThisModule->getScript().addToHash(Input->getInput()->decoratedPath(),
                                    Input->getContents());

  ScriptFile *scriptFile =
      make<ScriptFile>(ScriptFile::LDScript, ThisConfig, *ThisModule, *LSFile,
                       ThisModule->getIRBuilder()->getInputBuilder());

  LSFile->setParsed();
  LSFile->setScriptFile(scriptFile);

  bool successfullyParsed =
      getScriptReader()->readScript(ThisConfig, *scriptFile);
  if (layoutInfo)
    layoutInfo->closeLinkerScript();

  if (!successfullyParsed) {
    ThisConfig.raise(Diag::file_has_error)
        << Input->getInput()->getResolvedPath();
    return false;
  }

  if (scriptFile->hasSectionsCommand())
    ThisModule->getScript().setHasSectionsCmd();
  return true;
}

bool ObjectLinker::readAndActivateLinkerScript(
    InputFile *Input, ScriptFile::ScriptActivationKind Kind) {
  LinkerScriptFile *linkerScriptFile = llvm::dyn_cast<LinkerScriptFile>(Input);
  assert(linkerScriptFile && "Expected linker script input");

  if (Kind == ScriptFile::ScriptActivationKind::Early) {
    assert(!linkerScriptFile->isEarlyActivated() &&
           "Linker script is already early activated");
    if (linkerScriptFile->isEarlyActivated())
      return true;
  } else {
    assert(!linkerScriptFile->isFullyActivated() &&
           "Linker script is already fully activated");
    if (linkerScriptFile->isFullyActivated())
      return true;
  }

  if (!parseLinkerScript(Input))
    return false;

  ScriptFile *S = linkerScriptFile->getScript();
  eld::Expected<void> E = S->activate(*ThisModule, Kind);
  if (!E) {
    ThisConfig.raiseDiagEntry(std::move(E.error()));
    if (!ThisConfig.getDiagEngine()->diagnose())
      return false;
  }

  if (Kind == ScriptFile::ScriptActivationKind::Early)
    linkerScriptFile->setEarlyActivated();
  else
    linkerScriptFile->setFullyActivated();

  Input->setUsed(true);
  return true;
}

bool ObjectLinker::readInputs(const std::vector<Node *> &InputVector) {
  typedef std::vector<Node *>::const_iterator Iter;

  for (Iter Begin = InputVector.begin(), End = InputVector.end(); Begin != End;
       ++Begin) {
    // is a group node
    if ((*Begin)->getKind() == Node::GroupStart) {
      eld::RegisterTimer T("Read Start Group and End Group",
                           "Input Group Processing (supplemental)",
                           ThisConfig.getOptions().printTimingStats());
      getGroupReader()->readGroup(Begin, ThisConfig, isPostLTOPhase());
      continue;
    }

    if ((*Begin)->getKind() == Node::LibStart) {
      eld::RegisterTimer T("Read Start Lib and End Lib",
                           "Input Group Processing (supplemental)",
                           ThisConfig.getOptions().printTimingStats());
      getLibReader()->readLib(Begin, ThisConfig, isPostLTOPhase());
      continue;
    }

    FileNode *Node = llvm::dyn_cast<FileNode>(*Begin);

    if (!Node)
      continue;

    Input *Input = Node->getInput();
    // Resolve the path.
    if (!Input->resolvePath(ThisConfig)) {
      ThisModule->setFailure(true);
      return false;
    }
    if (!readAndProcessInput(Input, PostLTOPhase))
      return false;
    if (Input->getInputFile()->getKind() == InputFile::GNULinkerScriptKind) {
      // Read inputs that the script contains.
      if (!readInputs(
              llvm::dyn_cast<eld::LinkerScriptFile>(Input->getInputFile())
                  ->getNodes()))
        return false;
    }
  } // end of for
  return true;
}

bool ObjectLinker::normalize() {
  if (PostLTOPhase) {
    if (!insertPostLTOELF())
      return false;
  } else {
    parseIncludeOrExcludeLTOfiles();
    ThisModule->getNamePool().setupNullSymbol();
    addUndefSymbols();
    addDuplicateCodeInsteadOfTrampolines();
    addNoReuseOfTrampolines();
  }

  // Read all the inputs
  auto ReadSuccess =
      readInputs(ThisModule->getIRBuilder()->getInputBuilder().getInputs());
  if (!ReadSuccess) {
    return false;
  }

  if (!isBackendInitialized()) {
    ThisConfig.raise(Diag::error_unknown_target_emulation);
    return false;
  }

  getTargetBackend().addSymbols();

  // Initialize Default section mappings.
  if (!ThisModule->getScript().getLinkerScriptHasSectionsCommand())
    getTargetBackend().getInfo().InitializeDefaultMappings(*ThisModule);
  return true;
}

// FIXME: We should maybe parse version script after reading LTO-generated
// object files.
bool ObjectLinker::parseVersionScript() {
  if (ThisConfig.getOptions().hasDefaultSymver() &&
      (ThisConfig.isDynamicLink() || ThisConfig.getOptions().getForceDynamic()))
    createDefaultSymverNode();

  if (!ThisConfig.getOptions().getVersionScripts().empty()) {
    LayoutInfo *layoutInfo = ThisModule->getLayoutInfo();
    for (const auto &List : ThisConfig.getOptions().getVersionScripts()) {
      Input *VersionScriptInput =
          eld::make<Input>(List, ThisConfig.getDiagEngine(), Input::Script);
      if (!VersionScriptInput->resolvePath(ThisConfig))
        return false;
      // Create an Input file and set the input file to be of kind DynamicList
      InputFile *VersionScriptInputFile =
          InputFile::create(VersionScriptInput, InputFile::GNULinkerScriptKind,
                            ThisConfig.getDiagEngine());
      addInputFileToTar(VersionScriptInputFile,
                        eld::MappingFile::VersionScript);
      VersionScriptInput->setInputFile(VersionScriptInputFile);
      // Record the dynamic list script in the Map file.
      if (layoutInfo)
        layoutInfo->recordVersionScript(List);
      // Read the dynamic List file
      ScriptFile VersionScriptReader(
          ScriptFile::VersionScript, ThisConfig, *ThisModule,
          *(llvm::dyn_cast<eld::LinkerScriptFile>(VersionScriptInputFile)),
          ThisModule->getIRBuilder()->getInputBuilder());
      bool SuccessFullInParse =
          getScriptReader()->readScript(ThisConfig, VersionScriptReader);
      if (!SuccessFullInParse)
        return false;
      ThisModule->addVersionScript(VersionScriptReader.getVersionScript());
      if (!registerVersionScriptNodes(VersionScriptReader.getVersionScript(),
                                      VersionScriptInput->decoratedPath()))
        return false;
    }
  }

  // VersionScript objects parsed from a VERSION{} block embedded directly
  // inside a -T linker script (recorded by readLinkerScript(), which runs
  // before the target backend is guaranteed to exist). Process them here,
  // where registerVersionScriptNodes() can safely touch the backend.
  for (const VersionScript *VS : ThisModule->getLinkerScriptVersionScripts()) {
    if (!registerVersionScriptNodes(
            VS, VS->getInputFile()->getInput()->decoratedPath()))
      return false;
  }

  return true;
}

void ObjectLinker::createDefaultSymverNode() {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  InputFile *Input =
      ThisModule->getInternalInput(Module::InternalInputType::SymbolVersioning);
  VersionScript *VS = eld::make<VersionScript>(Input);
  VersionScriptNode *VSN = VS->createVersionScriptNode();
  const GeneralOptions &Options = ThisConfig.getOptions();
  std::string VersionName = Options.getSOName();
  if (VersionName.empty())
    VersionName =
        std::string(llvm::sys::path::filename(Options.outputFileName()));

  VSN->setName(eld::make<StrToken>(VersionName));
  VSN->switchToGlobal();
  VSN->addSymbol(eld::make<ScriptSymbol>("*"));
  ThisModule->addVersionScript(VS);
  registerVersionScriptNodes(VS, Input->getInput()->decoratedPath());
#else
  ThisConfig.raise(Diag::warn_unsupported_option) << "--default-symver";
#endif
}

bool ObjectLinker::registerVersionScriptNodes(const VersionScript *VS,
                                              llvm::StringRef DecoratedPath) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  llvm::StringSet<> SeenVersionNames;
  for (const VersionScriptNode *N : ThisModule->getVersionScriptNodes())
    if (N && !N->isAnonymous())
      SeenVersionNames.insert(N->getName());
#endif

  for (auto &VersionScriptNode : VS->getNodes()) {
    if (!VersionScriptNode->isAnonymous()) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      getTargetBackend().setShouldEmitVersioningSections(true);
#else
      ThisConfig.raise(Diag::unsupported_version_node) << DecoratedPath;
      continue;
#endif
    }
    if (VersionScriptNode->hasDependency()) {
#ifndef ELD_ENABLE_SYMBOL_VERSIONING
      continue;
#else
      llvm::StringRef Dependency = VersionScriptNode->getDependency();
      if (Dependency == VersionScriptNode->getName() ||
          !SeenVersionNames.contains(Dependency)) {
        ThisConfig.raise(Diag::error_unknown_version_node_dependency)
            << VersionScriptNode->getName() << Dependency << DecoratedPath;
        return false;
      }
#endif
    }
    // FIXME: Why did we reach here at all if the version script parsing
    // failed? Shouldn't we have exited before reaching here?
    if (VersionScriptNode->hasError()) {
      ThisConfig.raise(Diag::error_parsing_version_script) << DecoratedPath;
      return false;
    }
    ThisModule->addVersionScriptNode(VersionScriptNode);
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    if (!VersionScriptNode->isAnonymous())
      SeenVersionNames.insert(VersionScriptNode->getName());
#endif
  }
  return true;
}

void ObjectLinker::assignVersionNodesToSymbols() {
  eld::RegisterTimer T("Assign Version Nodes to Symbols", "Version Scripts",
                       ThisConfig.getOptions().printTimingStats());
  auto &NP = ThisModule->getNamePool();
  auto &VersionNodes = ThisModule->getVersionScriptNodes();

  if (VersionNodes.empty())
    return;

  auto canAssignVersionNode = [](const ResolveInfo &R) {
    return (R.isDefine() || R.isCommon()) && !R.isDyn();
  };

  auto getVersionDesc = [](const VersionSymbol *VS) -> std::string {
    auto *node = VS->getBlock()->getNode();
    if (node->isAnonymous())
      return VS->isGlobal() ? "VER_NDX_GLOBAL" : "VER_NDX_LOCAL";
    return (node->getName() + (VS->isGlobal() ? "(global)" : "(local)")).str();
  };
  std::vector<ResolveInfo *> VSApplicableSymbols;
  for (auto &G : NP.getGlobals()) {
    ResolveInfo *R = G.getValue();
    if (canAssignVersionNode(*R))
      VSApplicableSymbols.push_back(R);
  }
  // Precompute flat pattern lists in precedence order. Each list is walked
  // per-symbol during assignment, so each thread reads a shared read-only
  // view and mutates only its own slot in Results below.
  //
  //   Phase 1 (exact patterns, first-wins across nodes; warns on any later
  //     exact match): forward node order, global-then-local within a node.
  //   Phase 2 (non-star wildcards, last-wins): reverse node order,
  //     local-then-global within a node.
  //   Phase 3 (match-all `*`, last-wins): same ordering as Phase 2.
  std::vector<VersionSymbol *> ExactPatterns;
  std::vector<VersionSymbol *> WildcardPatterns;
  std::vector<VersionSymbol *> MatchAllPatterns;

  auto isExactP = [](const VersionSymbol *Vs) {
    return !Vs->getSymbolPattern()->hasGlob();
  };
  auto isNonStarWildcardP = [](const VersionSymbol *Vs) {
    const auto *p = Vs->getSymbolPattern();
    return p->hasGlob() && !p->isMatchAll();
  };
  auto isMatchAllP = [](const VersionSymbol *Vs) {
    return Vs->getSymbolPattern()->isMatchAll();
  };

  auto pushFiltered = [](VersionScriptBlock *Block, auto Filter,
                         std::vector<VersionSymbol *> &Out) {
    if (!Block)
      return;
    for (auto *vs : Block->getSymbols())
      if (Filter(vs))
        Out.push_back(vs);
  };

  for (const auto *N : VersionNodes) {
    pushFiltered(N->getGlobalBlock(), isExactP, ExactPatterns);
    pushFiltered(N->getLocalBlock(), isExactP, ExactPatterns);
  }
  for (auto It = VersionNodes.rbegin(); It != VersionNodes.rend(); ++It) {
    pushFiltered((*It)->getLocalBlock(), isNonStarWildcardP, WildcardPatterns);
    pushFiltered((*It)->getGlobalBlock(), isNonStarWildcardP, WildcardPatterns);
  }
  for (auto It = VersionNodes.rbegin(); It != VersionNodes.rend(); ++It) {
    pushFiltered((*It)->getLocalBlock(), isMatchAllP, MatchAllPatterns);
    pushFiltered((*It)->getGlobalBlock(), isMatchAllP, MatchAllPatterns);
  }

  bool CheckUndefinedVersion =
      !ThisConfig.getOptions().getAllowUndefinedVersion();
  if (VSApplicableSymbols.empty() && !CheckUndefinedVersion)
    return;
  std::vector<std::atomic_bool> exactPatternHasMatch;
  if (CheckUndefinedVersion) {
    exactPatternHasMatch = std::vector<std::atomic_bool>(ExactPatterns.size());
    for (size_t I = 0; I < ExactPatterns.size(); ++I)
      exactPatternHasMatch[I].store(false, std::memory_order_relaxed);
  }

  // Per-symbol decision. Reads only shared read-only state (NamePool,
  // pattern lists, config flags); writes only to a caller-provided slot.
  // Emits diagnostics via ThisConfig.raise which is thread-safe.
  auto assignOneSymbol = [&](ResolveInfo *R) -> VersionSymbol * {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    std::optional<std::string> demangledName;
#endif

    auto matchesR = [&](VersionSymbol *VS) {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      if (VS->isExternCpp() && !demangledName)
        demangledName = eld::string::getDemangledName(R->getNonVersionedName());
      return VS->matched(*R, NP,
                         demangledName ? llvm::StringRef(*demangledName)
                                       : llvm::StringRef());
#else
      return VS->getSymbolPattern()->matches(*R);
#endif
    };

    auto trace = [&](VersionSymbol *Scope) -> VersionSymbol * {
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
      if (Scope && ThisConfig.getPrinter()->traceSymbolVersioning())
        ThisConfig.raise(Diag::trace_version_script_matched_scope)
            << R->getDecoratedName(/*DoDemangle=*/false)
            << getVersionDesc(Scope);
#endif
      return Scope;
    };

    // Phase 1: exact patterns, first-wins. Keep scanning after the first
    // match so that any later exact match in a subsequent node emits the
    // reassignment warning.
    VersionSymbol *scope = nullptr;
    for (size_t I = 0; I < ExactPatterns.size(); ++I) {
      VersionSymbol *vs = ExactPatterns[I];
      if (!matchesR(vs))
        continue;
      if (CheckUndefinedVersion)
        exactPatternHasMatch[I].store(true, std::memory_order_relaxed);
      if (!scope) {
        scope = vs;
      } else if (ThisConfig.showVersionScriptWarnings()) {
        InputFile *verSymInputFile =
            vs->getBlock()->getNode()->getVersionScript().getInputFile();
        ThisConfig.raise(Diag::warn_version_script_reassign)
            << verSymInputFile->getInput()->decoratedPath() << R->getNameData()
            << getVersionDesc(scope) << getVersionDesc(vs);
      }
    }
    if (scope)
      return trace(scope);

    // Phase 2: non-star wildcards, last-wins.
    for (VersionSymbol *vs : WildcardPatterns)
      if (matchesR(vs))
        return trace(vs);

    // Phase 3: match-all, last-wins.
    for (VersionSymbol *vs : MatchAllPatterns)
      if (matchesR(vs))
        return trace(vs);

    return nullptr;
  };

  std::vector<VersionSymbol *> Results(VSApplicableSymbols.size(), nullptr);

  bool useThreads = ThisConfig.getOptions().getNumThreads() > 1 &&
                    ThisConfig.isAssignVersionScriptNodesMultiThreaded();
  if (!useThreads) {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_disabled) << "AssignVersionScriptNodes";
    for (size_t i = 0; i < VSApplicableSymbols.size(); ++i)
      Results[i] = assignOneSymbol(VSApplicableSymbols[i]);
  } else {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_enabled)
          << "AssignVersionScriptNodes"
          << ThisConfig.getOptions().getNumThreads();
    llvm::parallelFor(0, VSApplicableSymbols.size(), [&](size_t I) {
      Results[I] = assignOneSymbol(VSApplicableSymbols[I]);
    });
  }

  // Serial merge: writes to SymbolScopes are single-threaded. Preserves the
  // hash-map's non-concurrent-insert invariant and keeps the diff minimal.
  for (size_t i = 0; i < VSApplicableSymbols.size(); ++i) {
    if (Results[i]) {
      Results[i]->getSymbolPattern()->addResolveInfoToContainer(
          VSApplicableSymbols[i]);
      getTargetBackend().addSymbolScope(VSApplicableSymbols[i], Results[i]);
    }
  }
  if (CheckUndefinedVersion) {
    for (size_t I = 0; I < ExactPatterns.size(); ++I)
      if (!exactPatternHasMatch[I].load(std::memory_order_relaxed))
        ThisConfig.raise(Diag::error_undefined_version)
            << getVersionDesc(ExactPatterns[I])
            << ExactPatterns[I]->getSymbolPattern()->getName();
  }
}

std::string ObjectLinker::getLTOTempPrefix() const {
  std::string OutFileName = ThisConfig.getOptions().outputFileName();
  auto &SaveTempsDir = ThisConfig.getOptions().getSaveTempsDir();
  if (SaveTempsDir) {
    llvm::SmallString<256> Path(*SaveTempsDir);
    llvm::sys::path::append(Path,
                            Twine(llvm::sys::path::filename(OutFileName)));
    OutFileName = std::string(Path);
  }
  return (Twine(OutFileName) + Twine(".llvm-lto.")).str();
}

llvm::Expected<std::unique_ptr<llvm::raw_fd_ostream>>
ObjectLinker::createLTOTempFile(size_t Number, bool Asm,
                                SmallString<256> &FileName) const {

  std::optional<std::string> Prefix;
  std::string Suffix;
  if (Asm) {
    Suffix = "s";
    // Also use non-temporary location for output asm file with -emit-asm,
    // independently from --save-temps.
    Prefix = ThisModule->getLinker()->getLinkerDriver()->isRunLTOOnly()
                 ? getLTOTempPrefix()
                 : LTOTempPrefix;
  } else {
    if (auto P = ThisConfig.getOptions().getLTOObjPath()) {
      // Do not add suffix to file names created from --lto-obj-path.
      // It may be worth to not add ".0" even without --lto-obj-path,
      // but for now, keep existing convention.
      if (Number == 0)
        Number = -1;
      Prefix = P;
    } else {
      Suffix = "o";
      Prefix = LTOTempPrefix;
    }
  }

  int FD;
  std::error_code EC;
  std::string ErrMsg;
  if (Prefix) {
    FileName = *Prefix;
    if (Number != size_t(-1))
      FileName += Twine(Number).str();
    if (!Suffix.empty())
      FileName += "." + Suffix;
    EC = llvm::sys::fs::openFileForWrite(FileName, FD);
    ErrMsg = std::string(FileName);
  } else {
    EC = llvm::sys::fs::createTemporaryFile("llvm-lto", Suffix, FD, FileName);
    ErrMsg = "Could not create unique LTO object file";
  }
  if (EC) {
    ErrMsg += ": " + EC.message();
    ThisConfig.raise(Diag::fatal_no_codegen_compile) << ErrMsg;
    return make_error<StringError>(EC);
  }

  return std::make_unique<llvm::raw_fd_ostream>(FD, true);
}

std::unique_ptr<llvm::raw_fd_ostream>
ObjectLinker::createLTOOutputFile() const {
  int FD;
  std::string FileName = ThisConfig.getOptions().outputFileName();
  if (std::error_code EC = llvm::sys::fs::openFileForWrite(FileName, FD)) {
    ThisConfig.raise(Diag::fatal_no_codegen_compile)
        << FileName << ": " << EC.message();
    return {};
  }

  return std::make_unique<llvm::raw_fd_ostream>(FD, true);
}

void ObjectLinker::addInputFileToTar(const std::string &Name,
                                     eld::MappingFile::Kind K) {
  auto *OutputTar = ThisModule->getOutputTarWriter();
  if (!OutputTar || !llvm::sys::fs::exists(Name))
    return;
  OutputTar->createAndAddFile(Name, Name, K, /*isLTO*/ false);
}

void ObjectLinker::parseDynList() {
  if (!ThisConfig.getOptions().hasDynamicList())
    return;

  for (const auto &DynListEntry :
       ThisConfig.getOptions().getDynamicSymbolRange()) {
    if (!parseListFile(DynListEntry, ScriptFile::DynamicList))
      return;
  }
}

void ObjectLinker::dataStrippingOpt() {
  // Garbege collection
  if (ThisModule->getIRBuilder()->shouldRunGarbageCollection())
    runGarbageCollection("GC");
}

void ObjectLinker::runGarbageCollection(const std::string &Phase,
                                        bool CommonSectionsOnly) {
  eld::RegisterTimer T("Perform Garbage collection", "Garbage Collection",
                       ThisConfig.getOptions().printTimingStats());
  GarbageCollection GC(ThisConfig, getTargetBackend(), *ThisModule);
  GC.run(Phase, CommonSectionsOnly);
  GCHasRun = true;
}

bool ObjectLinker::getInputs(std::vector<InputFile *> &Inputs) {
  eld::Module::obj_iterator Obj, ObjEnd = ThisModule->objEnd();
  for (Obj = ThisModule->objBegin(); Obj != ObjEnd; ++Obj)
    Inputs.push_back(*Obj);
  return true;
}

///
/// readRelocations - read all relocation entries
///
bool ObjectLinker::readRelocations() {
  std::vector<InputFile *> Inputs;
  getInputs(Inputs);
  for (auto *Ai : Inputs) {
    if (!Ai->isObjectFile())
      continue;
    // Dont read relocations from inputs that are specified
    // with just symbols attribute
    if (Ai->getInput()->getAttribute().isJustSymbols())
      continue;
    ObjectFile *Obj = llvm::dyn_cast<ObjectFile>(Ai);
    if (Obj->isInputRelocsRead())
      continue;
    if (ThisModule->getPrinter()->isVerbose())
      ThisConfig.raise(Diag::reading_relocs)
          << Obj->getInput()->decoratedPath();
    Obj->setInputRelocsRead();
    eld::Expected<bool> ExpReadRelocs =
        getRelocObjParser()->readRelocations(*Ai);
    if (!ExpReadRelocs.has_value())
      ThisConfig.raiseDiagEntry(std::move(ExpReadRelocs.error()));
    if (!ExpReadRelocs.has_value() || !ExpReadRelocs.value())
      return false;
  }
  return true;
}

void ObjectLinker::mergeNonAllocStrings(
    std::vector<OutputSectionEntry *> OutputSections,
    ObjectBuilder &Builder) const {
  for (OutputSectionEntry *O : OutputSections) {
    for (auto *RC : O->getRuleContainer()) {
      for (Fragment *F : RC->getSection()->getFragmentList()) {
        if (F->getOwningSection()->isAlloc())
          continue;
        auto *Strings = llvm::dyn_cast<MergeStringFragment>(F);
        if (!Strings)
          continue;
        Builder.mergeStrings(Strings, O);
      }
    }
  }
}

void ObjectLinker::mergeIdenticalStrings() const {
  /// FIXME: Why do we not have ObjectBuilder as a member variable?
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  /// We can multithread across output sections as there is no shared state
  /// between them wrt string merging. When global string merging is enabled,
  /// strings would need to be placed in one Module, so threads should
  /// not be used.
  bool UseThreads = ThisConfig.useThreads();
  bool GlobalMerge = ThisConfig.getOptions().shouldGlobalStringMerge();
  eld::plugin::ThreadPool *Pool = ThisModule->getThreadPool();
  auto MergeStrings = [&](OutputSectionEntry *O) {
    for (RuleContainer *RC : *O) {
      for (Fragment *F : RC->getSection()->getFragmentList()) {
        if (!F->isMergeStr())
          continue;
        // if global merge is enabled then non-alloc strings have already been
        // merged
        if (GlobalMerge && !F->getOwningSection()->isAlloc())
          continue;
        Builder.mergeStrings(llvm::cast<MergeStringFragment>(F),
                             F->getOutputELFSection()->getOutputSection());
      }
    }
  };

  std::vector<OutputSectionEntry *> OutputSections;

  /// Run MergeStrings for every output section. Output sections are split
  /// between the section table contained in Module and SectionMap depending
  /// on if the section is an orphan section. These two sets of output sections
  /// are non-overlapping.
  for (ELFSection *S : *ThisModule) {
    if (!S->getOutputSection())
      continue;
    /// REL/RELA linker internal input sections are added to the section table
    /// and may be assigned to an existing OutputSectionEntry. Skip these
    /// sections to avoid merging strings for the same output section more than
    /// once.
    if (S->isRelocationSection())
      continue;
    OutputSections.push_back(S->getOutputSection());
  }
  for (auto *O : ThisModule->getScript().getSectionMap().getOutputSections()) {
    OutputSections.push_back(O);
  }

  /// if GlobalMerge is enabled, merge non-alloc strings first without threads
  /// then use threads for the rest.
  if (GlobalMerge)
    mergeNonAllocStrings(OutputSections, Builder);

  for (OutputSectionEntry *O : OutputSections) {
    if (UseThreads)
      Pool->run(std::bind(MergeStrings, O));
    else
      MergeStrings(O);
  }
  if (UseThreads)
    Pool->wait();
}

void ObjectLinker::mergeIdenticalConstants() const {
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  bool UseThreads = ThisConfig.useThreads();
  eld::plugin::ThreadPool *Pool = ThisModule->getThreadPool();
  auto MergeConstants = [&](OutputSectionEntry *O) {
    for (RuleContainer *RC : *O) {
      for (Fragment *F : RC->getSection()->getFragmentList()) {
        auto *Constants = llvm::dyn_cast<MergeDataFragment>(F);
        if (!Constants)
          continue;
        Builder.mergeConstants(Constants, O);
      }
    }
  };

  for (OutputSectionEntry *O : ThisModule->getScript().getSectionMap()) {
    if (UseThreads)
      Pool->run(std::bind(MergeConstants, O));
    else
      MergeConstants(O);
  }
  if (UseThreads)
    Pool->wait();
}

void ObjectLinker::fixMergeStringAndConstantRelocations() const {
  bool MergeStrings = ThisConfig.getOptions().getMergeStrings();
  bool MergeConstants = ThisConfig.getOptions().getMergeConstants();

  for (InputFile *I : ThisModule->getObjectList()) {
    if (I->isInternal())
      continue;
    ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(I);
    if (!Obj)
      continue;
    for (ELFSection *S : Obj->getRelocationSections()) {
      if (MergeStrings && (ThisModule->getPrinter()->isVerbose() ||
                           ThisModule->getPrinter()->traceMergeStrings()))
        ThisConfig.raise(Diag::handling_merge_strings_for_section)
            << S->getDecoratedName(ThisConfig.getOptions())
            << S->getInputFile()->getInput()->decoratedPath(true);
      if (MergeConstants && (ThisModule->getPrinter()->isVerbose() ||
                             ThisModule->getPrinter()->traceMergeConstants()))
        ThisConfig.raise(Diag::handling_merge_constants_for_section)
            << S->getDecoratedName(ThisConfig.getOptions())
            << S->getInputFile()->getInput()->decoratedPath(true);
      if (MergeStrings)
        getTargetBackend().getRelocator()->doMergeStrings(S);
      if (MergeConstants)
        getTargetBackend().getRelocator()->doMergeConstants(S);
    }
  }
}

void ObjectLinker::doMergeStringsAndConstants() {
  if (ThisConfig.isLinkPartial())
    return;
  if (ThisConfig.getOptions().getMergeStrings()) {
    eld::RegisterTimer T("Merge strings", "Link Summary",
                         ThisConfig.getOptions().printTimingStats());
    mergeIdenticalStrings();
  }
  if (ThisConfig.getOptions().getMergeConstants()) {
    eld::RegisterTimer T("Merge constants", "Link Summary",
                         ThisConfig.getOptions().printTimingStats());
    mergeIdenticalConstants();
  }
  if (ThisConfig.getOptions().getMergeStrings() ||
      ThisConfig.getOptions().getMergeConstants())
    fixMergeStringAndConstantRelocations();
}

void ObjectLinker::assignOutputSections(std::vector<eld::InputFile *> &Inputs) {
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  auto Start = std::chrono::steady_clock::now();
  Builder.assignOutputSections(Inputs, PostLTOPhase);
  // Refresh matched inputs for each rule before relocation scan. We need this
  // to infer output properties from script merged inputs before layout is
  // finalized.
  RuleContainer::updateMatchedSections(*ThisModule);
  // FIXME: Perhaps transfer entry section ownership to GarbageCollection as
  // Entry sections are only relevant with garbage collection.
  // Currently, entry section are computed even if garbage-collection is not
  // enabled.
  collectEntrySections();
  LayoutInfo *LayoutInfo = ThisModule->getLayoutInfo();
  if (LayoutInfo && LayoutInfo->LayoutInfo::showInitialLayout()) {
    TextLayoutPrinter *TextMapPrinter = ThisModule->getTextMapPrinter();
    if (TextMapPrinter)
      TextMapPrinter->printLayout(*ThisModule);
  }
  // FIXME: SectionMatcher plugins should not consume time under
  // 'LinkerScriptRuleMatch' timing category!
  if (!Builder.initializePluginsAndProcess(Inputs,
                                           plugin::Plugin::SectionMatcher))
    return;
  auto End = std::chrono::steady_clock::now();
  if (ThisModule->getPrinter()->allStats())
    ThisConfig.raise(Diag::linker_script_rule_matching_time)
        << (int)std::chrono::duration<double, std::milli>(End - Start).count();
}

namespace {
// Final-link CIE deduplication requires one output section for all .eh_frame
// inputs. Skip inputs that have no output section.
void checkEhFrameOutput(LinkerConfig &Config,
                        llvm::ArrayRef<EhFrameFragment *> EhFrames) {
  const OutputSectionEntry *First = nullptr;
  for (const EhFrameFragment *Frame : EhFrames) {
    const OutputSectionEntry *Output =
        Frame->getOwningSection()->getOutputSection();
    if (!Output)
      continue;
    if (!First) {
      First = Output;
    } else if (Output != First) {
      auto GetOrigin = [](const OutputSectionEntry *Entry) {
        const OutputSectDesc *Desc = Entry->getOutputSectDesc();
        return Desc && Desc->hasInputFileInContext()
                   ? Desc->getContext()
                   : std::string("no linker-script definition");
      };
      Config.raise(Diag::error_multiple_eh_frame_output_sections)
          << First->getName() << Output->getName() << GetOrigin(First)
          << GetOrigin(Output);
      return;
    }
  }
}
} // namespace

bool ObjectLinker::mergeInputSections(
    ObjectBuilder &Builder, std::vector<Section *> &Sections,
    std::vector<EhFrameFragment *> &EhFrameFragments) {
  bool IsPartialLink = ThisConfig.isLinkPartial();
  for (auto &Section : Sections) {
    if (Section->isBitcode())
      continue;
    ELFSection *Sect = llvm::dyn_cast<ELFSection>(Section);
    bool HasSectionData = Sect->hasSectionData();
    if (Sect->isIgnore() || Sect->isDiscard())
      continue;
    switch (Sect->getKind()) {
    // Some *INPUT sections should not be merged.
    case LinkerSectionKind::Null:
    case LinkerSectionKind::NamePool:
    case LinkerSectionKind::Discard:
    case LinkerSectionKind::Version:
      // skip
      continue;
    case LinkerSectionKind::Relocation:
    case LinkerSectionKind::LinkOnce: {
      if (Sect->getLink()->isIgnore() || Sect->getLink()->isDiscard())
        Sect->setKind(LinkerSectionKind::Ignore);
      break;
    }
    case LinkerSectionKind::Target:
      if (getTargetBackend().DoesOverrideMerge(Sect)) {
        getTargetBackend().mergeSection(Sect);
        break;
      }
      LLVM_FALLTHROUGH;
    case LinkerSectionKind::EhFrame: {
      if (Sect->getKind() == LinkerSectionKind::EhFrame) {
        auto *EhFrame = llvm::cast<EhFrameSection>(Sect);
        if (!EhFrame->splitEhFrameSection())
          return false;
        if (!EhFrame->createCIEAndFDEFragments(!IsPartialLink))
          return false;
        EhFrame->finishAddingFragments(*ThisModule);
        if (!IsPartialLink && EhFrame->getEhFrameFragment())
          EhFrameFragments.push_back(EhFrame->getEhFrameFragment());
        if (getTargetBackend().getEhFrameHdr() &&
            Sect->getKind() == LinkerSectionKind::EhFrame) {
          getTargetBackend().getEhFrameHdr()->addEhFrame(
              *llvm::dyn_cast<eld::EhFrameSection>(Sect)->getEhFrameFragment());
          // Since we found an EhFrame section, lets go ahead and start creating
          // the fragments necessary to create the .eh_frame_hdr section and
          // the filler eh_frame section.
          getTargetBackend().createEhFrameFillerAndHdrFragment();
        }
      }
    }
      LLVM_FALLTHROUGH;
    case LinkerSectionKind::SFrame: {
      if (Sect->getKind() == LinkerSectionKind::SFrame) {
        auto *SFS = llvm::dyn_cast<eld::SFrameSection>(Sect);
        if (SFS) {
          if (!SFS->parseSFrameSection())
            return false;
          // If --sframe-hdr is enabled, create the SFrame fragment in the
          // backend.
          if (getTargetBackend().getSFrameSection())
            getTargetBackend().createSFrameFragment();
        }
      }
    }
      LLVM_FALLTHROUGH;
    default: {
      if (!(HasSectionData || (IsPartialLink && Sect->isWanted())))
        continue; // skip

      ELFSection *OutSect = nullptr;
      if (nullptr !=
          (OutSect = Builder.mergeSection(getTargetBackend(), *Sect))) {
        Builder.updateSectionFlags(OutSect, Sect);
      }
      break;
    }
    } // end of switch
  } // for each section
  return true;
}

void ObjectLinker::sortByName(RuleContainer *I, bool SortRule) {
  if (SortRule) {
    std::stable_sort(I->getMatchedInputSections().begin(),
                     I->getMatchedInputSections().end(),
                     [](ELFSection *A, ELFSection *B) {
                       return (A->getName() < B->getName());
                     });
    return;
  }
  ELFSection *S = I->getSection();
  std::stable_sort(S->getFragmentList().begin(), S->getFragmentList().end(),
                   [](Fragment *A, Fragment *B) {
                     return (A->getOwningSection()->getName() <
                             B->getOwningSection()->getName());
                   });
}

void ObjectLinker::sortByAlignment(RuleContainer *I, bool SortRule) {
  if (SortRule) {
    std::stable_sort(I->getMatchedInputSections().begin(),
                     I->getMatchedInputSections().end(),
                     [](ELFSection *A, ELFSection *B) {
                       return (A->getAddrAlign() > B->getAddrAlign());
                     });
    return;
  }
  ELFSection *S = I->getSection();
  std::stable_sort(S->getFragmentList().begin(), S->getFragmentList().end(),
                   [](Fragment *A, Fragment *B) {
                     return (A->getOwningSection()->getAddrAlign() >
                             B->getOwningSection()->getAddrAlign());
                   });
}

void ObjectLinker::sortByInitPriority(RuleContainer *I, bool SortRule) {
  if (SortRule) {
    std::stable_sort(I->getMatchedInputSections().begin(),
                     I->getMatchedInputSections().end(),
                     [](ELFSection *A, ELFSection *B) {
                       return (A->getPriority() < B->getPriority());
                     });
    return;
  }
  ELFSection *S = I->getSection();
  std::stable_sort(S->getFragmentList().begin(), S->getFragmentList().end(),
                   [](Fragment *A, Fragment *B) {
                     return (A->getOwningSection()->getPriority() <
                             B->getOwningSection()->getPriority());
                   });
}

bool ObjectLinker::sortSections(RuleContainer *I, bool SortRule) {
  eld::RegisterTimer T("Sort Sections", "Merge Sections",
                       ThisConfig.getOptions().printTimingStats());
  if (!SortRule && (!(I->getSection()->hasSectionData())))
    return false;

  WildcardPattern::SortPolicy P = WildcardPattern::SortPolicy::SORT_NONE;

  if (I->getMatchSpec().hasFile())
    P = I->getMatchSpec().getFilePattern().getSortPolicy();

  if (P == WildcardPattern::SortPolicy::SORT_NONE) {
    if (!I->getMatchSpec().hasSections())
      return false;

    const StrToken *E = I->getMatchSpec().getSectionPatterns().front();

    if (E->getKind() != StrToken::Wildcard)
      return false;

    const WildcardPattern &Pattern = llvm::cast<WildcardPattern>(*E);
    P = Pattern.getSortPolicy();
    if (P == WildcardPattern::SortPolicy::SORT_NONE &&
        ThisConfig.getOptions().isSortSectionEnabled()) {
      if (ThisConfig.getOptions().isSortSectionByName())
        P = WildcardPattern::SORT_BY_NAME;
      else if (ThisConfig.getOptions().isSortSectionByAlignment())
        P = WildcardPattern::SORT_BY_ALIGNMENT;
    }
  }

  switch (P) {
  default:
    break;
  case WildcardPattern::SortPolicy::SORT_BY_NAME:
    sortByName(I, SortRule);
    return true;
  case WildcardPattern::SortPolicy::SORT_BY_ALIGNMENT:
    sortByAlignment(I, SortRule);
    return true;
  case WildcardPattern::SortPolicy::SORT_BY_NAME_ALIGNMENT:
    sortByAlignment(I, SortRule);
    sortByName(I, SortRule);
    return true;
  case WildcardPattern::SortPolicy::SORT_BY_ALIGNMENT_NAME:
    sortByName(I, SortRule);
    sortByAlignment(I, SortRule);
    return true;
  case WildcardPattern::SortPolicy::SORT_BY_INIT_PRIORITY:
    sortByInitPriority(I, SortRule);
    return true;
  }
  return false;
}

bool ObjectLinker::createOutputSection(ObjectBuilder &Builder,
                                       OutputSectionEntry *Output,
                                       bool PostLayout) {
  uint64_t OutAlign = 0x0;
  bool IsPartialLink = ThisConfig.isLinkPartial();

  ELFSection *OutSect = Output->getSection();
  OutSect->setOutputSection(Output);
  if (OutSect->getKind() != LinkerSectionKind::NamePool)
    OutSect->setAddrAlign(0);
  OutputSectionEntry::iterator In, InBegin, InEnd;
  InBegin = Output->begin();
  InEnd = Output->end();

  // force output alignment from ldscript if any
  if (Output->getProlog().hasAlign()) {
    Output->getProlog().getAlign().evaluateAndRaiseError();
    OutAlign = Output->getProlog().getAlign().result();
    if (OutAlign && !isPowerOf2_64(OutAlign)) {
      ThisConfig.raise(Diag::error_non_power_of_2_value_to_align_output_section)
          << Output->getProlog().getAlign().getContext()
          << utility::toHex(OutAlign) << OutSect->getName();
      if (!ThisConfig.getDiagEngine()->diagnose())
        return false;
    }
    if (OutSect->getAddrAlign() < OutAlign)
      OutSect->setAddrAlign(OutAlign);
  }

  RuleContainer *FirstNonEmptyRule = nullptr;

  for (In = InBegin; In != InEnd; ++In) {
    ELFSection *InSect = (*In)->getSection();
    bool IsDirty = (*In)->isDirty();
    if (IsDirty) {
      InSect->setType(0);
      InSect->setFlags(0);
    }
    if (InSect->isWanted())
      OutSect->setWanted(true);
    // Recalculate alignment if the input rule is dirty.
    if (IsDirty) {
      size_t Alignment = 1;
      for (auto &F : InSect->getFragmentList()) {
        if (Alignment < F->getAlignment())
          Alignment = F->getAlignment();
        F->getOwningSection()->setMatchedLinkerScriptRule(*In);
        F->getOwningSection()->setOutputSection(Output);
        Builder.mayChangeSectionTypeOrKind(InSect, F->getOwningSection());
        Builder.updateSectionFlags(InSect, F->getOwningSection());
      }
      InSect->setAddrAlign(Alignment);
    }
    if (InSect->hasFragments() && !FirstNonEmptyRule)
      FirstNonEmptyRule = *In;

    if (Builder.moveIntoOutputSection(InSect, OutSect)) {
      Builder.mayChangeSectionTypeOrKind(OutSect, InSect);
      Builder.updateSectionFlags(OutSect, InSect);
    }
    InSect->setOutputSection(Output);
  }

  finalizeOutputSectionFlags(Output);

  // Set the first fragment in the output section.
  Output->setFirstNonEmptyRule(FirstNonEmptyRule);

  Output->setOrder(getTargetBackend().getSectionOrder(*OutSect));

  // Assign offsets.
  assignOffset(Output);
  if (!ThisConfig.getDiagEngine()->diagnose())
    return false;

  if (OutSect->getSize() || OutSect->isWanted()) {
    std::lock_guard<std::mutex> Guard(Mutex);
    if (IsPartialLink)
      OutSect->setWanted(true);
    ThisModule->addOutputSectionToTable(OutSect);
  }
  return true;
}

bool ObjectLinker::initializeMerge() {
  if (AllInputSections.size())
    return true;
  {
    eld::RegisterTimer T("Prepare Input Files For Merge", "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    // Gather all input sections.
    eld::Module::obj_iterator Obj, ObjEnd = ThisModule->objEnd();
    for (Obj = ThisModule->objBegin(); Obj != ObjEnd; ++Obj) {
      ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(*Obj);
      if (!ObjFile)
        ASSERT(0, "input is not an object file :" +
                      (*Obj)->getInput()->decoratedPath());
      for (auto &Sect : ObjFile->getSections()) {
        addInputSection(Sect);
        if (!ThisModule->getLayoutInfo())
          continue;
        ThisModule->getLayoutInfo()->recordSectionStat(Sect);
      }
    }
  }
  return true;
}

bool ObjectLinker::updateInputSectionMappingsForPlugin() {
  eld::RegisterTimer T("Update Input Rules For Plugin", "Merge Sections",
                       ThisConfig.getOptions().printTimingStats());
  // Initialize merging of sections.
  initializeMerge();

  // Clear the vector of sections collected by the rules.
  for (auto *Out :
       ThisModule->getScript().getSectionMap().getOutputSections()) {
    for (auto &In : *Out)
      In->clearSections();
  }
  for (auto &Section : AllInputSections) {
    if (Section->isBitcode())
      continue;
    ELFSection *Sect = llvm::dyn_cast<ELFSection>(Section);
    switch (Sect->getKind()) {
    // Some *INPUT sections should not be merged.
    case LinkerSectionKind::Null:
    case LinkerSectionKind::NamePool:
      continue;
    default:
      if (!Sect->getMatchedLinkerScriptRule())
        continue;
      Sect->getMatchedLinkerScriptRule()->addMatchedSection(Sect);
    }
  }

  // Sort the rule.
  for (auto *Out :
       ThisModule->getScript().getSectionMap().getOutputSections()) {
    for (auto &In : *Out)
      sortSections(In, true);
  }
  return true;
}

bool ObjectLinker::finishAssignOutputSections() {
  eld::RegisterTimer T("Update Input Rules From Plugin", "Perform Layout",
                       ThisConfig.getOptions().printTimingStats());
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  // Override output sections again!!
  Builder.reAssignOutputSections(/*LW=*/nullptr);
  // Clear the section match map.
  ThisModule->getScript().clearAllSectionOverrides();
  updateInputSectionMappingsForPlugin();
  return true;
}

bool ObjectLinker::finishAssignOutputSections(const plugin::LinkerWrapper *LW) {
  eld::RegisterTimer T("Update Input Rules From Plugin", "Perform Layout",
                       ThisConfig.getOptions().printTimingStats());
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  // Update section mapping of pending section overrides associated with the
  // LinkerWrapper LW.
  Builder.reAssignOutputSections(LW);
  // Clear section overrides associated with the LinkerWrapper LW.
  ThisModule->getScript().clearSectionOverrides(LW);
  updateInputSectionMappingsForPlugin();
  return true;
}

bool ObjectLinker::runOutputSectionIteratorPlugin() {
  {
    LinkerScript::PluginVectorT PluginList =
        ThisModule->getScript().getPluginForType(
            plugin::Plugin::OutputSectionIterator);
    if (!PluginList.size())
      return true;

    auto cleanup = llvm::scope_exit([this, PluginList]() {
      // Fragment movement verification is only done for CreatingSections link
      // state because fragments cannot be moved in any other link state.
      if (ThisModule->isLinkStateCreatingSections()) {
        for (auto *P : PluginList) {
          auto ExpVerifyFragmentMoves = P->verifyFragmentMovements();
          if (!ExpVerifyFragmentMoves) {
            ThisConfig.raiseDiagEntry(
                std::move(ExpVerifyFragmentMoves.error()));
            ThisModule->setFailure(true);
          }
        }
      }
    });

    for (auto &P : PluginList) {
      if (!P->init(ThisModule->getOutputTarWriter()))
        return false;
    }

    for (auto &P : PluginList) {
      plugin::PluginBase *L = P->getLinkerPlugin();
      for (auto *Out :
           ThisModule->getScript().getSectionMap().getOutputSections())
        (llvm::dyn_cast<plugin::OutputSectionIteratorPlugin>(L))
            ->processOutputSection(plugin::OutputSection(Out));
    }

    for (auto &P : PluginList) {
      if (!P->run(ThisModule->getScript().getPluginRunList())) {
        ThisModule->setFailure(true);
        return false;
      }
    }

    if (PluginList.size()) {
      for (auto &P : PluginList) {
        if (!P->destroy()) {
          ThisModule->setFailure(true);
          return false;
        }
      }
    }
  }

  return !ThisModule->getLinkFail();
}

/// mergeSections - put allinput sections into output sections
bool ObjectLinker::mergeSections() {
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  // Output section iterator plugin.
  {
    eld::RegisterTimer T("Init", "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    // Initialize merging of input sections.
    if (!initializeMerge())
      return false;

    // Plugin support.
    if (!updateInputSectionMappingsForPlugin())
      return false;
  }

  setCommonSectionsFallbackToBSS();
  setCopyRelocSectionsFallbackToBSS();

  {
    eld::RegisterTimer T("Universal Plugin", "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    auto &PM = ThisModule->getPluginManager();
    ThisModule->setLinkState(LinkState::ActBeforeSectionMerging);
    if (!PM.callActBeforeSectionMergingHook())
      return false;
  }

  // Output section iterator plugin.
  {
    eld::RegisterTimer T("Plugin: Output Section Iterator Before Layout",
                         "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    // For backward compatibility
    ThisModule->setLinkState(LinkState::BeforeLayout);
    if (!runOutputSectionIteratorPlugin())
      return false;
    ThisModule->setLinkState(LinkState::ActBeforeSectionMerging);
  }

  // Merge all the input sections.
  std::vector<EhFrameFragment *> EhFrameFragments;
  bool Merged;
  {
    eld::RegisterTimer T("Merge Input Sections", "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    Merged = mergeInputSections(Builder, AllInputSections, EhFrameFragments);
  }

  if (Merged && !ThisConfig.isLinkPartial())
    checkEhFrameOutput(ThisConfig, EhFrameFragments);

  // Update plugins from the YAML config file specified.
  {
    eld::RegisterTimer T("Update Output Sections With Plugins",
                         "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    if (!ThisModule->updateOutputSectionsWithPlugins()) {
      ThisModule->setFailure(true);
      return false;
    }
  }

  // Create output sections.
  auto Sections = ThisModule->getScript().getSectionMap().getOutputSections();

  ThisModule->setLinkState(LinkState::CreatingSections);
  if (!ThisConfig.getDiagEngine()->diagnose())
    return false;

  {
    eld::RegisterTimer T("Plugin: Output Section Iterator Creating Sections",
                         "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    if (!initializeOutputSectionsAndRunPlugin())
      return false;
  }

  reportPendingPluginRuleInsertions();
  reportPendingScriptSectionInsertions();

  {
    eld::RegisterTimer T("Create Output Section", "Merge Sections",
                         ThisConfig.getOptions().printTimingStats());
    // Prepass: apply SUBALIGN to first fragments per input section per output
    // section serially to avoid races in parallel output creation.
    applySubAlign();
    std::vector<OutputSectionEntry *> OutSections;
    for (auto Out = Sections.begin(), OutEnd = Sections.end(); Out != OutEnd;
         ++Out) {
      OutSections.push_back(*Out);
    }
    for (auto &S : *ThisModule) {
      OutputSectionEntry *O = S->getOutputSection();
      if (O)
        OutSections.push_back(O);
    }

    if (ThisConfig.getOptions().getNumThreads() <= 1 ||
        !ThisConfig.isCreateOutputSectionsMultiThreaded()) {
      for (auto &O : OutSections)
        createOutputSection(Builder, O);
    } else {
      eld::plugin::ThreadPool *Pool = ThisModule->getThreadPool();
      for (OutputSectionEntry *O : OutSections)
        Pool->run([this, &Builder, O] { createOutputSection(Builder, O); });
      Pool->wait();
    }

    if (!ThisConfig.getDiagEngine()->diagnose()) {
      if (ThisModule->getPrinter()->isVerbose())
        ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }
    {
      eld::RegisterTimer T("Assign Group Sections Offset", "Merge Sections",
                           ThisConfig.getOptions().printTimingStats());
      assignOffsetToGroupSections();
    }
  }
  return true;
}

bool ObjectLinker::initializeOutputSectionsAndRunPlugin() {
  for (auto *O : ThisModule->getScript().getSectionMap().getOutputSections()) {
    for (auto &In : *O)
      sortSections(In, false);
  }
  return runOutputSectionIteratorPlugin();
}

void ObjectLinker::applySubAlign() {
  std::unordered_set<ELFSection *> seen;

  for (auto *O : ThisModule->getScript().getSectionMap().getOutputSections()) {
    auto &prolog = O->getProlog();
    if (!prolog.hasSubAlign())
      continue;
    uint64_t subAlign;
    prolog.getSubAlign().eval();
    prolog.getSubAlign().commit();
    subAlign = prolog.getSubAlign().result();
    // Validate SUBALIGN is power of 2
    if (subAlign != 0 && !llvm::isPowerOf2_64(subAlign)) {
      ThisConfig.raise(Diag::error_subalign_not_power_of_two)
          << prolog.getSubAlign().getContext() << utility::toHex(subAlign)
          << O->getName();
      continue;
    }
    for (RuleContainer *R : *O) {
      ELFSection *inSect = R->getSection();
      for (Fragment *F : inSect->getFragmentList()) {
        ELFSection *owningSect = F->getOwningSection();
        if (owningSect->getKind() == LinkerSectionKind::OutputSectData) {
          continue;
        }
        if (owningSect && seen.insert(owningSect).second) {
          // Warn if SUBALIGN is reducing the section alignment
          if (ThisConfig.showLinkerScriptWarnings() &&
              F->getAlignment() > subAlign) {
            ThisConfig.raise(Diag::warn_subalign_less_than_section_alignment)
                << utility::toHex(subAlign) << utility::toHex(F->getAlignment())
                << owningSect->getLocation(0, ThisConfig.getOptions());
          }
          F->setAlignment(subAlign);
          inSect->setAddrAlign(std::max(
              static_cast<uint64_t>(inSect->getAddrAlign()), subAlign));
        }
      }
    }
  }
}

void ObjectLinker::assignOffset(OutputSectionEntry *Out) {
  int64_t O = 0;
  const ELFSection *OutSection = Out->getSection();
  bool HasRules = ThisModule->getScript().linkerScriptHasRules();
  for (auto &C : *Out) {
    C->getSection()->setOffset(O);
    for (auto &F : C->getSection()->getFragmentList()) {
      if (!F->isNull()) {
        F->setOffset(O);
        O = (F->getOffset(ThisConfig.getDiagEngine()) + F->getSize());
      }

      // Warn if any non-allocatable input section has been assigned to an
      // allocatable output section. Only check for this diagnostic if
      // section mapping rules are defined in the linker script.
      if (!HasRules)
        continue;
      const ELFSection *OwningSection = F->getOwningSection();
      if (OutSection->isAlloc() && !OwningSection->isAlloc())
        ThisConfig.raise(
            Diag::non_allocatable_section_in_allocatable_output_section)
            << OwningSection->getName()
            << OwningSection->getInputFile()->getInput()->decoratedPath()
            << OutSection->getName();
    }
    C->getSection()->setSize(O - C->getSection()->getOffset());
  }
  Out->getSection()->setSize(O);
}

void ObjectLinker::assignOffset(ELFSection *C) {
  int64_t O = 0;
  for (auto &F : C->getFragmentList()) {
    F->setOffset(O);
    O = (F->getOffset(ThisConfig.getDiagEngine()) + F->getSize());
  }
  C->setSize(O);
}

void ObjectLinker::assignOffsetToGroupSections() {
  for (auto &S : *ThisModule) {
    if (S->hasNoFragments())
      continue;
    if (!S->hasSectionData())
      continue;
    if (!S->isGroupKind())
      ThisConfig.raise(Diag::expected_group_section)
          << S->getDecoratedName(ThisConfig.getOptions());
    assignOffset(S);
  }
}

bool ObjectLinker::parseListFile(std::string Filename, uint32_t Type) {
  LayoutInfo *layoutInfo = ThisModule->getLayoutInfo();
  Input *SymbolListInput =
      eld::make<Input>(Filename, ThisConfig.getDiagEngine(), Input::Script);
  if (!SymbolListInput->resolvePath(ThisConfig))
    return false;
  // Create an Input file and set the input file to be of kind ExternList
  InputFile *SymbolListInputFile =
      InputFile::create(SymbolListInput, InputFile::GNULinkerScriptKind,
                        ThisConfig.getDiagEngine());
  eld::MappingFile::Kind K = MappingFile::Other;
  if (Type == ScriptFile::ExternList)
    K = MappingFile::ExternList;
  else if (Type == ScriptFile::DynamicList)
    K = MappingFile::DynamicList;
  SymbolListInputFile->setMappingFileKind(K);
  addInputFileToTar(SymbolListInputFile, K);
  SymbolListInput->setInputFile(SymbolListInputFile);
  // Record the dynamic list script in the Map file.
  if (layoutInfo)
    layoutInfo->recordLinkerScript(
        SymbolListInput->decoratedPath(), /*Found=*/true,
        SymbolListInput->wasRemapped()
            ? llvm::StringRef(SymbolListInput->getOriginalFileName())
            : llvm::StringRef());
  // Read the dynamic List file
  ScriptFile SymbolListReader(
      (ScriptFile::Kind)Type, ThisConfig, *ThisModule,
      *(llvm::dyn_cast<eld::LinkerScriptFile>(SymbolListInputFile)),
      ThisModule->getIRBuilder()->getInputBuilder());
  bool ParseSuccess =
      getScriptReader()->readScript(ThisConfig, SymbolListReader);
  if (!ParseSuccess)
    return false;
  if (Type == ScriptFile::DynamicList && SymbolListReader.getDynamicList()) {
    for (const auto &Sym : *SymbolListReader.getDynamicList()) {
      ThisModule->addScriptSymbolForDynamicListFile(SymbolListInputFile, Sym);
      ThisModule->getDynamicListSymbols().push_back(Sym);
    }
  }
  if (Type == ScriptFile::ExternList || Type == ScriptFile::DynamicList) {
    if (!SymbolListReader.activate(*ThisModule))
      return false;
  } else {
    for (auto *Sym : SymbolListReader.getExternList().getTokenRange()) {
      if (Type == ScriptFile::DuplicateCodeList)
        ThisModule->addToCopyFarCallSet(Sym->getName());
      else if (Type == ScriptFile::NoReuseTrampolineList)
        ThisModule->addToNoReuseOfTrampolines(Sym->getName());
    }
  }
  return true;
}

void ObjectLinker::addDuplicateCodeInsteadOfTrampolines() {
  if (ThisConfig.getOptions().hasNoCopyFarCallsFromFile())
    return;
  parseListFile(ThisConfig.getOptions().getCopyFarCallsFromFile(),
                ScriptFile::DuplicateCodeList);
}

void ObjectLinker::addNoReuseOfTrampolines() {
  if (ThisConfig.getOptions().hasNoReuseOfTrampolinesFile())
    return;
  parseListFile(ThisConfig.getOptions().getNoReuseOfTrampolinesFile(),
                ScriptFile::NoReuseTrampolineList);
}

/// addUndefSymbols - add any symbols specified by the -u flag
///   @return true if symbols added
bool ObjectLinker::addUndefSymbols() {
  for (const auto &ExternListEntry :
       ThisConfig.getOptions().getExternSymbolRange()) {
    if (!parseListFile(ExternListEntry, ScriptFile::ExternList))
      return false;
  }

  LDSymbol *OutputSym = nullptr;
  Resolver::Result Result;
  // Add the entry symbol.
  if (ThisConfig.getOptions().hasEntry()) {
    if (string::isValidCIdentifier(ThisConfig.getOptions().getEntry()))
      ThisConfig.getOptions().getUndefSymList().emplace_back(
          eld::make<StrToken>(ThisConfig.getOptions().getEntry()));
  }

  if (!ThisConfig.getOptions().getUndefSymList().empty()) {
    for (auto *UndefSym : ThisConfig.getOptions().getUndefinedSymbolRange()) {
      InputFile *I = ThisModule->getInternalInput(
          eld::Module::InternalInputType::ExternList);
      ThisModule->getNamePool().insertSymbol(
          I, UndefSym->getName(), false, eld::ResolveInfo::NoType,
          eld::ResolveInfo::Undefined, eld::ResolveInfo::Global, 0, 0,
          eld::ResolveInfo::Default, nullptr, Result,
          false /* isPostLTOPhase */, false, 0, ThisModule->getPrinter());
      // create a output LDSymbol. All external symbols are entry symbols.
      OutputSym = make<LDSymbol>(Result.Info, false);
      Result.Info->setOutSymbol(OutputSym);
      // Initialize origin.
      Result.Info->setResolvedOrigin(I);
      ThisModule->addNeededSymbol(UndefSym->getName());
    }
  }

  auto &DynExpSymbols = ThisConfig.getOptions().getExportDynSymList();
  for (const auto &S : DynExpSymbols) {
    InputFile *I = ThisModule->getInternalInput(
        eld::Module::InternalInputType::DynamicExports);
    ThisModule->getNamePool().insertSymbol(
        I, S->getName(), false, eld::ResolveInfo::NoType,
        eld::ResolveInfo::Undefined, eld::ResolveInfo::Global, 0, 0,
        eld::ResolveInfo::Default, NULL, Result, false /* isPostLTOPhase */,
        false, 0, ThisModule->getPrinter());
    // create a output LDSymbol. All external symbols are entry symbols.
    OutputSym = make<LDSymbol>(Result.Info, false);
    Result.Info->setOutSymbol(OutputSym);
    // Initialize origin.
    Result.Info->setResolvedOrigin(I);
    ThisModule->addNeededSymbol(S->getName());
  }
  return true;
}

bool ObjectLinker::addSymbolToOutput(const ResolveInfo &Info) const {
  // Dont add bitcode symbols to output.
  if (Info.isBitCode())
    return false;

  // Dont add section symbols.
  if (Info.isSection())
    return false;

  // Dont add internal symbols.
  if (Info.getVisibility() == ResolveInfo::Internal)
    return false;

  // Dont add undefined symbols, that are garbage collected
  if (Info.isUndef() && Info.getOutputSymbol() &&
      Info.getOutputSymbol()->shouldIgnore())
    return false;

  // If its the dot symbol, dont add to output.
  if (Info.getOutputSymbol() &&
      Info.getOutputSymbol() == ThisModule->getDotSymbol())
    return false;

  // Dont add symbols for which we dont have an outsymbol.
  if (nullptr == Info.getOutputSymbol())
    return false;

  if (Info.getOutputSymbol()->getFragRef() &&
      Info.getOutputSymbol()->getFragRef()->isDiscard())
    return false;

  // if the symbols defined in the Ignore sections (e.g. discared by GC), then
  // not to put them to output
  if ((Info.getOutputSymbol()->hasFragRef() &&
       Info.getOwningSection()->isIgnore()))
    return false;

  // if the symbols defined in the Ignore sections (e.g. discared by Plugin),
  // then not to put them to output.
  if ((Info.getOutputSymbol()->hasFragRef() &&
       Info.getOwningSection()->isDiscard()))
    return false;

  // Set the Used property.
  InputFile *ResolvedOrigin = Info.getResolvedOrigin();

  if (ResolvedOrigin) {
    if (!Info.isFile())
      ResolvedOrigin->setUsed(true);
  }

  static InputFile *I = ThisModule->getInternalInput(
      eld::Module::InternalInputType::DynamicExports);
  if (Info.isUndef() && ResolvedOrigin && ResolvedOrigin == I)
    return false;

  if ((ResolvedOrigin && ResolvedOrigin->isInternal()) &&
      (!Info.isWeak() && Info.isUndef() &&
       (ThisConfig.getOptions().getErrorStyle() == GeneralOptions::llvm))) {
    ThisConfig.raise(Diag::symbol_undefined_by_user)
        << Info.getNameData() << ResolvedOrigin->getInput()->decoratedPath();
    return false;
  }

  // If this is a undefined reference to wrapper in LTO generated native
  // object, it is handled with references. It is now an artifact from its
  // bitcode file. So ignore this symbol
  if (Info.isUndef() && ResolvedOrigin &&
      ThisModule->hasWrapReference(Info.getNameData()) &&
      ResolvedOrigin->isBitcode())
    return false;

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  if (Info.isDyn() && Info.getOutputSymbol() &&
      Info.getOutputSymbol()->shouldIgnore())
    return false;
  // Filter out non-canonical halves of a versioned alias pairs.
  if (getTargetBackend().isNonCanonicalVersionedSym(&Info))
    return false;
#endif
  // Let the backend choose to add the symbol to the output.
  if (!getTargetBackend().addSymbolToOutput(const_cast<ResolveInfo *>(&Info)))
    return false;

  return true;
}

bool ObjectLinker::mayBeAddSectionSymbol(ELFSection *S) {
  if (S->isRelocationKind())
    return false;
  InputFile *I =
      ThisModule->getInternalInput(Module::InternalInputType::Sections);
  if (!S->isWanted() && !S->getSize())
    return false;
  ResolveInfo *SymInfo = ThisModule->getNamePool().createSymbol(
      I, S->getName().str(), false, ResolveInfo::Section, ResolveInfo::Define,
      ResolveInfo::Local,
      0x0, // size
      ResolveInfo::Default, false /*isPostLTOPhase*/);
  LDSymbol *Sym = make<LDSymbol>(SymInfo, false);
  SymInfo->setOutSymbol(Sym);
  Fragment *F = S->getOutputSection()->getFirstFrag();
  FragmentRef *FragRef = FragmentRef::null();
  if (!F)
    return false;
  FragRef = make<FragmentRef>(*F, 0);
  Sym->setFragmentRef(FragRef);
  // Record the section for lookup.
  ThisModule->recordSectionSymbol(S, SymInfo);
  // Add to the symbol table.
  ThisModule->addSymbol(SymInfo);
  return true;
}

bool ObjectLinker::addSectionSymbols() {
  // create and add section symbols for each output section
  for (auto *S : ThisModule->getScript().getSectionMap().getOutputSections())
    mayBeAddSectionSymbol(S->getSection());
  for (auto &S : *ThisModule)
    mayBeAddSectionSymbol(S);
  return true;
}

bool ObjectLinker::addSymbolsToOutput() {

  // Traverse all the free ResolveInfo and add the output symobols to output
  for (auto &L : ThisModule->getNamePool().getLocals()) {
    accountSymForTotalSymStats(*L);
    if (addSymbolToOutput(*L))
      ThisModule->addSymbol(L);
    else
      accountSymForDiscardedSymStats(*L);
  }

  // We should not be adding any symbol from dynamic shared libraries into
  // getGlobals.
  // Traverse all the resolveInfo and add the output symbol to output
  for (auto &G : ThisModule->getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    accountSymForTotalSymStats(*R);
    if (addSymbolToOutput(*R))
      ThisModule->addSymbol(R);
    else
      accountSymForDiscardedSymStats(*R);
  }

  // The option --unresolved-symbols is ignored for partial linking
  if (ThisConfig.isLinkPartial())
    return true;

  // Note the string version is checked here. This is to make sure the default
  // behavior is not affected by this functionality. The default behavior is
  // really used by so many customers and lets not break it.
  if (ThisConfig.getOptions().getReportUndefPolicy().empty() ||
      (ThisConfig.getOptions().getReportUndefPolicy() == "ignore-all"))
    return true;

  bool HasError = false;
  for (auto &G : ThisModule->getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    bool NeedSymbolInOutput = addSymbolToOutput(*R);
    // All dynamic symbols in shared libraries are processed here.
    if (!NeedSymbolInOutput) {
      // Skip if the symbol is not dynamic.
      if (!R->isDyn())
        continue;
      // Unfortunately we need to check again.
      if (R->getOutputSymbol() &&
          R->getOutputSymbol() == ThisModule->getDotSymbol())
        continue;
      // If the symbol is undef and not weak, and the symbol needs to be
      // reported, lets report it
      if (R->isUndef() && !R->isWeak()) {
        if (!ThisModule->getLinker()->shouldIgnoreUndefine(R->isDyn())) {
          HasError = true;
          ThisConfig.raise(Diag::undefined_symbol)
              << R->getNameData()
              << R->getResolvedOrigin()->getInput()->decoratedPath();
        }
      }
      continue;
    }
    // If the undefined symbol needs to be reported because the linker
    // was passed an option for unresolved symbol policy, lets do that.
    if (getTargetBackend().canIssueUndef(R)) {
      HasError = true;
      ThisConfig.raise(Diag::undefined_symbol)
          << R->getNameData()
          << R->getResolvedOrigin()->getInput()->decoratedPath();
    }
  }

  if (HasError)
    ThisModule->setFailure(true);

  return !HasError;
}

/// addStandardSymbols - shared object and executable files need some
/// standard symbols
///   @return if there are some input symbols with the same name to the
///   standard symbols, return false
bool ObjectLinker::addStandardSymbols() {
  return getTargetBackend().initStandardSymbols();
}

/// addTargetSymbols - some targets, such as MIPS and ARM, need some
/// target-dependent symbols
///   @return if there are some input symbols with the same name to the
///   target symbols, return false
bool ObjectLinker::addTargetSymbols() {
  getTargetBackend().initTargetSymbols();
  return true;
}

bool ObjectLinker::processInputFiles() {
  std::vector<InputFile *> Inputs;
  getInputs(Inputs);
  return getTargetBackend().processInputFiles(Inputs);
}

/// addScriptSymbols - define symbols from the command line option or linker
/// scripts.
bool ObjectLinker::addScriptSymbols() {

  LinkerScript &Script = ThisModule->getScript();

  uint64_t SymValue = 0x0;
  LDSymbol *Symbol = nullptr;
  bool Ret = true;
  // go through the entire symbol assignments
  for (auto &AssignCmd : Script.getAssignments()) {
    llvm::StringRef SymName = AssignCmd->getName();
    InputFile *ScriptInput = AssignCmd->getInputFileInContext();
    if (!ScriptInput) {
      ThisConfig.raise(Diag::internal_error_script_symbol_missing_context)
          << SymName;
      Ret = false;
      continue;
    }
    ResolveInfo::Type Type = ResolveInfo::NoType;
    ResolveInfo::Visibility Vis = ResolveInfo::Default;
    size_t Size = 0;
    ResolveInfo *OldInfo = ThisModule->getNamePool().findInfo(SymName.str());
    Symbol = nullptr;

    if (AssignCmd->isProvideOrProvideHidden()) {
      if (getTargetBackend().isSymInProvideMap(SymName)) {
        if (ThisConfig.showLinkerScriptWarnings())
          ThisConfig.raise(Diag::warn_provide_sym_redecl)
              << AssignCmd->getContextWithLineNumber() << SymName;
        continue;
      }
      getTargetBackend().addProvideSymbol(SymName, AssignCmd);
      if (!ThisModule->getAssignmentForSymbol(SymName))
        ThisModule->addAssignment(SymName, AssignCmd);
      continue;
    }
    // if the symbol does not exist, we can set type to NOTYPE
    // else we retain its type, same goes for size - 0 or retain old value
    // and visibility - Default or retain
    if (OldInfo != nullptr) {
      Type = static_cast<ResolveInfo::Type>(OldInfo->getType());
      Vis = OldInfo->getVisibility();
      Size = OldInfo->getSize();
    }
    PluginManager &PM = ThisModule->getPluginManager();
    SymbolInfo SymInfo(SymName, ScriptInput, Size, ResolveInfo::Absolute, Type,
                       Vis, ResolveInfo::Define,
                       /*isBitCode=*/false);
    // We do not create input symbols for non object file symbols!
    DiagnosticPrinter *DP = ThisConfig.getPrinter();
    auto OldErrorCount = DP->getNumErrors() + DP->getNumFatalErrors();
    PM.callVisitSymbolHook(/*sym=*/nullptr, SymName, SymInfo);
    auto NewErrorCount = DP->getNumErrors() + DP->getNumFatalErrors();
    if (NewErrorCount > OldErrorCount)
      Ret = false;
    // Add symbol and refine the visibility if needed
    switch (AssignCmd->getType()) {
    case Assignment::HIDDEN:
      Vis = ResolveInfo::Hidden;
      LLVM_FALLTHROUGH;
    // Fall through
    case Assignment::DEFAULT: {
      LLVM_FALLTHROUGH;
    case Assignment::FILL:
      // Add an absolute symbol
      if (!AssignCmd->isDot())
        Symbol =
            ThisModule->getIRBuilder()
                ->addSymbol<eld::IRBuilder::Force, eld::IRBuilder::Unresolve>(
                    ScriptInput, SymName.str(), Type, ResolveInfo::Define,
                    ResolveInfo::Absolute, Size, SymValue, FragmentRef::null(),
                    Vis, true /*PostLTOPhase*/);
      LLVM_FALLTHROUGH;
    case Assignment::ASSERT:
    case Assignment::PRINT:
      AssignCmd->setUsed(true);
      break;
    }
    case Assignment::PROVIDE_HIDDEN:
    case Assignment::PROVIDE:
      continue;
    }
    if (Symbol) {
      Symbol->setShouldIgnore(false);
      Symbol->getResolveInfo()->setResolvedOrigin(ScriptInput);
      Symbol->setScriptDefined();
      Symbol->getResolveInfo()->setInBitCode(false);
    }
    // Record that there was an assignment for this symbol.
    // If there is a relocation to this symbol, the symbols contained in the
    // assignment also need to be considered as part of the list of symbols
    // that will be live.
    if (Symbol)
      ThisModule->addAssignment(Symbol->getResolveInfo()->getNameData(),
                                AssignCmd);
  }

  return Ret;
}

bool ObjectLinker::addDynListSymbols() {
  // Dynamic list is only for non-shared libraries that use dynamic symbol
  // tables
  if (ThisConfig.isSharedLibraryOrPIE() && !ThisConfig.getOptions().isPIE())
    return true;
  bool NoError = true;
  std::vector<ScriptSymbol *> &DynListSyms =
      ThisModule->getDynamicListSymbols();
  std::unordered_set<ScriptSymbol *> UsedPatterns;
  for (auto &G : ThisModule->getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    LDSymbol *Sym = ThisModule->getNamePool().findSymbol(R->getNameData());
    bool ShouldExport = !R->isUndef() &&
                        R->getVisibility() == ResolveInfo::Default && Sym &&
                        !Sym->shouldIgnore();
    if (DynamicListExports.count(R->getNameData())) {
      if (ShouldExport)
        R->setExportToDyn();
      continue;
    }
    for (auto &Pattern : DynListSyms) {
      if (Pattern->matched(*R)) {
        if (ShouldExport)
          R->setExportToDyn();
        UsedPatterns.insert(Pattern);
        break;
      }
    }
  }
  if (ThisConfig.getOptions().getErrorStyle() == GeneralOptions::llvm) {
    for (const auto &E : DynListSyms)
      if (!UsedPatterns.count(E)) {
        NoError = false;
        ThisConfig.raise(Diag::dynlist_symbol_undefined_by_user)
            << E->getName();
      }
  }
  // No further processing is done for dynamic list symbols
  DynListSyms.clear();
  DynamicListExports.clear();
  return NoError;
}

size_t ObjectLinker::getRelocSectSize(uint32_t Type, uint32_t Count) {
  return Count * (Type == llvm::ELF::SHT_RELA
                      ? getTargetBackend().getRelaEntrySize()
                      : getTargetBackend().getRelEntrySize());
}

uint32_t ObjectLinker::getEmitRelocSectionType() const {
  return getTargetBackend().getRelocator()->getRelocSectionType();
}

ELFSection *
ObjectLinker::getEmitRelocOutputTargetSection(Relocation *Reloc) const {
  if (!Reloc || !Reloc->getTargetRef() || !Reloc->getTargetRef()->getFragment())
    return nullptr;

  ELFSection *OutputTargetSect =
      Reloc->getTargetRef()->getFragment()->getOwningSection();
  if (OutputTargetSect && OutputTargetSect->getOutputSection())
    OutputTargetSect = OutputTargetSect->getOutputSection()->getSection();
  return OutputTargetSect;
}

// The target relocation section will be seen in the output only if not
// discarded (linker script) or ignored (garbage collected)
void ObjectLinker::markRelocationOutputTargetSectionWanted(
    Relocation *Reloc) const {
  ELFSection *TargetSection = Reloc->targetSection();
  if (!TargetSection || TargetSection->isDiscard() || TargetSection->isIgnore())
    return;

  if (ELFSection *TargetOutputSection = TargetSection->getOutputELFSection())
    TargetOutputSection->setWantedInOutput();
}

ELFSection *ObjectLinker::createEmitRelocSection(ELFSection *OutputTargetSect,
                                                 uint32_t RelocSectionType,
                                                 uint32_t MaxAlignment,
                                                 uint32_t RelocCount) {
  if (!OutputTargetSect)
    return nullptr;

  std::string RelocSectionName = getTargetBackend().getOutputRelocSectName(
      OutputTargetSect->getName().str(), RelocSectionType);
  ELFSection *OutputRelocSect = ThisModule->createOutputSection(
      RelocSectionName, LinkerSectionKind::Relocation,
      RelocSectionType /* Kind */, 0x0, MaxAlignment);
  OutputRelocSect->setEntSize(RelocSectionType == llvm::ELF::SHT_RELA
                                  ? getTargetBackend().getRelaEntrySize()
                                  : getTargetBackend().getRelEntrySize());
  OutputTargetSect->setWantedInOutput(true);
  OutputRelocSect->setLink(OutputTargetSect);
  OutputRelocSect->setSize(getRelocSectSize(RelocSectionType, RelocCount));
  EmitRelocSectionMap[OutputTargetSect] = OutputRelocSect;
  return OutputRelocSect;
}

ELFSection *
ObjectLinker::findEmitRelocOutputSection(Relocation *Reloc,
                                         uint32_t RelocSectionType) const {
  ELFSection *TargetOutputSect = getEmitRelocOutputTargetSection(Reloc);
  if (!TargetOutputSect)
    return nullptr;

  auto It = EmitRelocSectionMap.find(TargetOutputSect);
  if (It != EmitRelocSectionMap.end())
    return It->second;

  return ThisModule->getSection(getTargetBackend().getOutputRelocSectName(
      TargetOutputSect->getName().str(), RelocSectionType));
}

void ObjectLinker::initializeEmitRelocCounts(
    llvm::DenseMap<ELFSection *, unsigned> &RelocCount) const {
  for (const auto &SectMap : EmitRelocSectionMap)
    RelocCount[SectMap.second] = 0;
}

void ObjectLinker::finalizeEmitRelocSectionSizes(
    const llvm::DenseMap<ELFSection *, unsigned> &RelocCount) {
  for (const auto &Kv : RelocCount)
    Kv.first->setSize(getRelocSectSize(Kv.first->getType(), Kv.second));
}

void ObjectLinker::createEmitRelocationSections() {
  if (!ThisConfig.getOptions().getEmitRelocs())
    return;

  struct EmitRelocSectionPlan {
    uint32_t RelocCount = 0;
    uint32_t MaxAlignment = 0;
  };

  // Apply all relocations of all inputs.
  // Use a MapVector so that output relocation sections are created in a
  // deterministic order.
  llvm::MapVector<ELFSection *, EmitRelocSectionPlan> OutputRelocPlans;
  const uint32_t RelocSectionType = getEmitRelocSectionType();

  eld::Module::obj_iterator Input, InEnd = ThisModule->objEnd();
  for (Input = ThisModule->objBegin(); Input != InEnd; ++Input) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*Input);
    if (!ObjFile)
      continue;
    for (auto &Rs : ObjFile->getRelocationSections()) {
      if (Rs->isIgnore())
        continue;
      if (Rs->isDiscard())
        continue;

      for (auto &Relocation : Rs->getLink()->getRelocations()) {
        if (getTargetBackend().maySkipRelocProcessing(Relocation))
          continue;

        auto CountRelocEntries = [&](class Relocation *Relocation) -> void {
          ELFSection *OutputTargetSect =
              getEmitRelocOutputTargetSection(Relocation);
          if (!OutputTargetSect)
            return;

          markRelocationOutputTargetSectionWanted(Relocation);
          auto &Plan = OutputRelocPlans[OutputTargetSect];
          ++Plan.RelocCount;
          Plan.MaxAlignment = std::max(Rs->getAddrAlign(), Plan.MaxAlignment);
        };
        CountRelocEntries(Relocation);
      } // for all relocations
    } // for all relocation section
  } // for all inputs
  for (const auto &Kv : OutputRelocPlans) {
    ELFSection *OutputTargetSect = Kv.first;
    const EmitRelocSectionPlan &Plan = Kv.second;
    createEmitRelocSection(OutputTargetSect, RelocSectionType,
                           Plan.MaxAlignment, Plan.RelocCount);
  }
}

namespace {

void addCopyReloc(GNULDBackend &LDBackend, ResolveInfo &Sym,
                  Relocation::Type Type) {
  ASSERT(Sym.getOutputSymbol()->hasFragRef(), "Unresolved copy relocation");
  // Copy relocations are created in the global section.
  ELFSection *S = LDBackend.getRelaDyn();
  Relocation &R = *S->createOneReloc();
  R.setType(Type);
  R.setTargetRef(Sym.getOutputSymbol()->getFragRef());
  R.setSymInfo(&Sym);
}

} // namespace

void ObjectLinker::createCopyRelocation(ResolveInfo &Sym,
                                        Relocation::Type Type) {
  // If there are multiple relocation for one symbol, the copy relocation is
  // created only for the first one. The symbol will be resolved to a local
  // symbol and all subsequent relocation will be for this local symbol.
  if (!Sym.isDyn())
    return;

  ResolveInfo *AliasSym = Sym.getAlias();

  // If the symbol thats externally used is the alias symbol and not the
  // original symbol, the linker needs to export the original symbol and
  // make the alias symbl point to the original symbol.
  if (AliasSym && !AliasSym->getOutputSymbol()) {
    LDSymbol &GlobalSymbol = getTargetBackend().defineSymbolforCopyReloc(
        *ThisModule->getIRBuilder(), AliasSym, &Sym);
    GlobalSymbol.getResolveInfo()->setResolvedOrigin(Sym.getResolvedOrigin());
    addCopyReloc(getTargetBackend(), *GlobalSymbol.getResolveInfo(), Type);
  }
  LDSymbol &CopySym = getTargetBackend().defineSymbolforCopyReloc(
      *ThisModule->getIRBuilder(), &Sym, &Sym);
  if (!AliasSym)
    addCopyReloc(getTargetBackend(), *CopySym.getResolveInfo(), Type);
}

void ObjectLinker::scanRelocationsHelper(InputFile *Input, size_t InputIndex,
                                         bool IsPartialLink, bool IsParallel,
                                         Relocator::CopyRelocs &CopyRelocSet) {
  ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(Input);
  if (!ObjFile)
    return;
  size_t SectIndex = 0;
  for (ELFSection *Rs : ObjFile->getRelocationSections()) {
    const size_t ThisSectIndex = SectIndex++;
    if (Rs->isIgnore() || Rs->isDiscard())
      continue;
    size_t RelocIndex = 0;
    for (Relocation *Relocation : Rs->getLink()->getRelocations()) {
      const size_t ThisRelocIndex = RelocIndex++;
      // Skip unneeded relocations
      if (getTargetBackend().maySkipRelocProcessing(Relocation))
        continue;
      ELFSection *RelocSection = Rs;
      // scan relocation
      if (IsPartialLink) {
        getTargetBackend().getRelocator()->partialScanRelocation(*Relocation,
                                                                 *RelocSection);
      } else if (!IsParallel) {
        getTargetBackend().getRelocator()->scanRelocation(
            *Relocation, *RelocSection, *Input, CopyRelocSet);
      } else {
        getTargetBackend().getRelocator()->scanRelocationParallel(
            *Relocation, *RelocSection, *Input, InputIndex, ThisSectIndex,
            ThisRelocIndex);
      }
    } // for all relocations
  } // for all relocation section
}

LinkerScript::PluginVectorT ObjectLinker::getLinkerPluginsWithRelocCallbacks() {
  const LinkerScript::PluginVectorT PluginVect =
      ThisModule->getScript().getPlugins();
  LinkerScript::PluginVectorT PluginsWithCallbacks;
  for (Plugin *P : PluginVect) {
    if (P->hasRegisteredRelocations())
      PluginsWithCallbacks.push_back(P);
  }
  return PluginsWithCallbacks;
}

bool ObjectLinker::scanRelocations(bool IsPartialLink) {
  const LinkerScript::PluginVectorT PluginVect =
      getLinkerPluginsWithRelocCallbacks();
  const bool HasRelocCallbacks = !PluginVect.empty();

  getTargetBackend().provideSymbols();
  Relocator *Reloc = getTargetBackend().getRelocator();

  const auto &Inputs = ThisModule->getObjectList();
  const bool RunParallel = !IsPartialLink &&
                           ThisConfig.getOptions().getNumThreads() > 1 &&
                           ThisConfig.isScanRelocationsMultiThreaded();

  // Preserve the original serial callback order. Callbacks may change state
  // used to filter later relocations or add relocations to later sections.
  if (HasRelocCallbacks) {
    for (InputFile *Input : Inputs) {
      const auto *ObjFile = llvm::dyn_cast<ELFObjectFile>(Input);
      if (!ObjFile)
        continue;
      for (ELFSection *Rs : ObjFile->getRelocationSections()) {
        if (Rs->isIgnore() || Rs->isDiscard())
          continue;
        for (Relocation *R : Rs->getLink()->getRelocations()) {
          if (getTargetBackend().maySkipRelocProcessing(R))
            continue;
          for (Plugin *P : PluginVect)
            P->callReloc(R->getType(), R);
        }
      }
    }
  }

  Relocator::CopyRelocs CopyRelocSet;
  if (!RunParallel) {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_disabled) << "ScanRelocations";
    for (size_t I = 0; I != Inputs.size(); ++I)
      scanRelocationsHelper(Inputs[I], I, IsPartialLink, false, CopyRelocSet);
  } else {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_enabled)
          << "ScanRelocations" << ThisConfig.getOptions().getNumThreads();
    Reloc->initScanRelocations();
    std::atomic<size_t> NextInput{0};
    size_t NumWorkers = std::min<size_t>(
        ThisConfig.getOptions().getNumThreads(), Inputs.size());
    llvm::parallelFor(0, NumWorkers, [&](size_t) {
      for (size_t I; (I = NextInput.fetch_add(1, std::memory_order_relaxed)) <
                     Inputs.size();)
        scanRelocationsHelper(Inputs[I], I, IsPartialLink, true, CopyRelocSet);
    });
  }

  if (RunParallel)
    Reloc->scanDeferredRelocations(CopyRelocSet);

  // assume there is only one copy relocation type per target
  Relocation::Type CopyRelocType = getTargetBackend().getCopyRelType();
  for (ResolveInfo *Sym : CopyRelocSet)
    createCopyRelocation(*Sym, CopyRelocType);

  // If there is a undefined symbol, fail the link. No point fixing the
  // relocations. This is overridden by --noinhibit-exec.
  if (!ThisConfig.getDiagEngine()->diagnose()) {
    if (ThisModule->getPrinter()->isVerbose())
      ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }
  return true;
}

bool ObjectLinker::finalizeScanRelocations() {
  getTargetBackend().finalizeScanRelocations();
  if (!ThisConfig.getDiagEngine()->diagnose()) {
    if (ThisModule->getPrinter()->isVerbose())
      ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }
  return true;
}

/// initStubs - initialize stub-related stuff.
bool ObjectLinker::initStubs() {
  // initialize BranchIslandFactory
  getTargetBackend().initBRIslandFactory();

  // initialize StubFactory
  getTargetBackend().initStubFactory();

  // initialize target stubs
  getTargetBackend().initTargetStubs();
  return true;
}

bool ObjectLinker::allocateCommonSymbols() {
  for (auto &G : ThisModule->getNamePool().getGlobals()) {
    ResolveInfo *R = G.getValue();
    if (R->isCommon() && !R->isBitCode())
      ThisModule->addCommonSymbol(R);
  }

  // Do not allocate common symbols for partial link unless define common
  // option is provided.
  if (ThisConfig.isLinkPartial() && !ThisConfig.getOptions().isDefineCommon())
    return true;
  if (!ThisModule->sortCommonSymbols())
    return false;
  return getTargetBackend().allocateCommonSymbols();
}

bool ObjectLinker::addDynamicSymbols() {
  getTargetBackend().sizeDynNamePools();
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  return ThisConfig.getDiagEngine()->diagnose();
#else
  return true;
#endif
}

void ObjectLinker::sizeDynamic() { getTargetBackend().sizeDynamic(); }

/// prelayout - help backend to do some modification before layout
bool ObjectLinker::prelayout() {
  getTargetBackend().preLayout();

  if (!ThisConfig.getDiagEngine()->diagnose())
    return false;

  getTargetBackend().reserveDynamic();

  getTargetBackend().initSymTab();

  createEmitRelocationSections();

  return true;
}

/// layout - linearly layout all output sections and reserve some space
/// for GOT/PLT
///   Because we do not support instruction relaxing in this early version,
///   if there is a branch can not jump to its target, we return false
///   directly
bool ObjectLinker::layout() { return getTargetBackend().layout(); }

/// prelayout - help backend to do some modification after layout
bool ObjectLinker::postlayout() { return getTargetBackend().postLayout(); }

bool ObjectLinker::printlayout() { return getTargetBackend().printLayout(); }

bool ObjectLinker::finalizeBeforeWrite() {
  getTargetBackend().finalizeBeforeWrite();
  return true;
}

/// finalizeSymbolValue - finalize the resolved symbol value.
///   Before relocate(), after layout(), ObjectLinker should correct value of
///   all
///   symbol.
bool ObjectLinker::finalizeSymbolValues() {
  for (auto *I : ThisModule->getSymbols())
    finalizeSymbolValue(I);
  return true;
}

/// Finalize one symbol.
void ObjectLinker::finalizeSymbolValue(ResolveInfo *I) const {
  if (I->isAbsolute() || I->getType() == ResolveInfo::File)
    return;

  if (I->getType() == ResolveInfo::ThreadLocal) {
    I->getOutputSymbol()->setValue(
        getTargetBackend().finalizeTLSSymbol(I->getOutputSymbol()));
    return;
  }

  if (I->getOutputSymbol()->hasFragRef() && I->getOutputSymbol()
                                                ->getFragRef()
                                                ->getFragment()
                                                ->getOwningSection()
                                                ->isDiscard())
    return;

  if (I->getOutputSymbol()->hasFragRef()) {
    // set the virtual address of the symbol. If the output file is
    // relocatable object file, the section's virtual address becomes zero.
    // And the symbol's value become section relative offset.
    uint64_t Value = I->getOutputSymbol()->getFragRef()->getOutputOffset(
        *ThisModule, ThisConfig);
    assert(nullptr != I->getOutputSymbol()->getFragRef()->getFragment());
    // For sections that are zero in size, there is no output section. Just
    // rely on the owning section name for now.
    ELFSection *Section = I->getOwningSection();
    if (Section->getOutputSection())
      Section = Section->getOutputSection()->getSection();
    if (Section->isAlloc())
      I->getOutputSymbol()->setValue(Value + Section->getAddr());
    else
      I->getOutputSymbol()->setValue(Value);
  }
}

/// relocate - applying relocation entries and create relocation
/// section in the output files
/// Create relocation section, asking GNULDBackend to
/// read the relocation information into RelocationEntry
/// and push_back into the relocation section
bool ObjectLinker::relocation(bool EmitRelocs) {
  // when producing relocatables, no need to apply relocation
  if (ThisConfig.isLinkPartial())
    return true;

  llvm::DenseMap<ELFSection *, unsigned> RelocCount;
  const uint32_t RelocSectionType = getEmitRelocSectionType();
  std::mutex EmitRelocsMutex;

  if (EmitRelocs)
    initializeEmitRelocCounts(RelocCount);

  // Keep the legacy hook for targets not yet using the backend computation.
  getTargetBackend().getRelocator()->computeTLSOffsets();
  getTargetBackend().computeTPToExecutableTLSBlockOffset();

  auto EmitOneReloc = [&](Relocation *Relocation) -> bool {
    if (!EmitRelocs)
      return true;
    ResolveInfo *Info = Relocation->getSymInfo();
    ELFSection *OutputSect =
        findEmitRelocOutputSection(Relocation, RelocSectionType);

    if (!OutputSect)
      return true;

    std::lock_guard<std::mutex> Guard(EmitRelocsMutex);

    Relocation::Type ExtType =
        getTargetBackend().getRemappedInternalRelocationType(
            Relocation->getType());

    if (ExtType != Relocation->getType() &&
        ThisModule->getPrinter()->isVerbose()) {
      ThisConfig.raise(Diag::verbose_remapped_internal_reloc)
          << getTargetBackend().getRelocator()->getName(Relocation->getType())
          << getTargetBackend().getRelocator()->getName(ExtType)
          << Relocation->getSourcePath(ThisConfig.getOptions());
    }

    eld::Relocation *R = eld::Relocation::Create(
        ExtType,
        getTargetBackend().getRelocator()->getSize(Relocation->getType()),
        Relocation->getTargetRef(), Relocation->getAddend());

    ResolveInfo *SymInfo = Info;

    if (Info->getType() == ResolveInfo::Section) {
      SymInfo = ThisModule->getSectionSymbol(Relocation->outputSection());
      // Get symbol offset from the relocation itself.
      if (!ThisConfig.getOptions().getEmitGNUCompatRelocs()) {
        R->setAddend(Relocation->symOffset(*ThisModule, ThisConfig));
      }
    }

    // set relocation target symbol to the output section symbol's
    // resolveInfo
    R->setSymInfo(SymInfo);
    OutputSect->addRelocation(R);
    RelocCount[OutputSect] += 1;
    return true;
  };

  auto ProcessObjectFile = [&](ObjectFile *ObjFile) -> bool {
    for (auto &Sect : ObjFile->getSections()) {
      if (Sect->isBitcode())
        continue;
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      if (!Section->hasRelocData())
        continue;
      if (Section->getKind() != LinkerSectionKind::Internal)
        continue;
      // Skip internal relocation sections.
      if (Section->isRelocationSection())
        continue;
      for (auto &Relocation : Section->getRelocations()) {
        Relocation->apply(*getTargetBackend().getRelocator(), ThisConfig);
      }
    }

    if (!ThisConfig.getDiagEngine()->diagnose()) {
      return false;
    }

    ELFFileBase *EObjFile = llvm::dyn_cast<ELFFileBase>(ObjFile);

    if (!EObjFile)
      return false;

    for (auto &Rs : EObjFile->getRelocationSections()) {
      if (Rs->isIgnore())
        continue;
      if (Rs->isDiscard())
        continue;
      auto ProcessReloc = [&](Relocation *Relocation) -> bool {
        // bypass the reloc if the symbol is in the discarded input section
        ResolveInfo *Info = Relocation->getSymInfo();

        // Dont process relocations that are relaxed.
        if (getTargetBackend().isRelocationRelaxed(Relocation))
          return false;

        ELFSection *ApplySect =
            Relocation->getTargetRef()->getFragment()->getOwningSection();
        if (ApplySect->isIgnore() || ApplySect->isDiscard())
          return false;

        if (!Info->getOutputSymbol()->hasFragRef() &&
            ResolveInfo::Section == Info->getType() &&
            ResolveInfo::Undefined == Info->getDesc())
          return false;

        if ((Info->getOutputSymbol()->hasFragRef() && Info->getOutputSymbol()
                                                          ->getFragRef()
                                                          ->getFragment()
                                                          ->getOwningSection()
                                                          ->isDiscard()))
          return false;

        ELFSection *TargetSect = Relocation->targetSection();
        if (Info->getOutputSymbol()->shouldIgnore() ||
            (Info->getOutputSymbol()->getFragRef() &&
             Info->getOutputSymbol()->getFragRef()->isDiscard()) ||
            (TargetSect && TargetSect->isIgnore())) {
          if (ThisModule->getPrinter()->isVerbose())
            ThisConfig.raise(Diag::applying_endof_image_address)
                << Info->getNameData()
                << Relocation->getTargetPath(ThisConfig.getOptions())
                << Relocation->getSourcePath(ThisConfig.getOptions());
          Relocation->getTarget() =
              getTargetBackend().getTombstoneValue(Relocation);
          return false;
        }
        return true;
      };
      for (auto &Relocation : Rs->getLink()->getRelocations()) {
        if (ProcessReloc(Relocation)) {
          if (EmitRelocs)
            EmitOneReloc(Relocation);
          Relocation->apply(*getTargetBackend().getRelocator(), ThisConfig);
        }
      } // for all relocations
    } // for all relocation section

    if (!ThisConfig.getDiagEngine()->diagnose()) {
      return false;
    }
    return true;
  };

  // apply all relocations of all inputs
  if (ThisConfig.getOptions().getNumThreads() <= 1 ||
      !ThisConfig.isApplyRelocationsMultiThreaded()) {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_disabled) << "ApplyRelocations";
    for (auto &Input : ThisModule->getObjectList()) {
      ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(Input);
      if (!ObjFile)
        continue;
      ProcessObjectFile(ObjFile);
    }
  } else {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_enabled)
          << "ApplyRelocations" << ThisConfig.getOptions().getNumThreads();
    eld::plugin::ThreadPool *Pool = ThisModule->getThreadPool();
    for (auto &Input : ThisModule->getObjectList()) {
      Pool->run([&, Input] {
        ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(Input);
        if (!ObjFile)
          return;
        ProcessObjectFile(ObjFile);
      });
    }
    Pool->wait();
  }

  if (EmitRelocs)
    finalizeEmitRelocSectionSizes(RelocCount);

  // apply relocations created by relaxation
  auto Sections = ThisModule->getScript().getSectionMap().getOutputSections();
  for (auto Out = Sections.begin(), OutEnd = Sections.end(); Out != OutEnd;
       ++Out) {
    for (auto *BI : (*Out)->getBranchIslands()) {
      for (auto *Reloc : BI->getRelocations())
        Reloc->apply(*getTargetBackend().getRelocator(), ThisConfig);
    }
  }

  // apply linker created relocations
  for (auto *R : getTargetBackend().getInternalRelocs()) {
    R->apply(*getTargetBackend().getRelocator(), ThisConfig);
  }

  // apply relocations
  if (!ThisConfig.getDiagEngine()->diagnose()) {
    return false;
  }
  return true;
}

/// emitOutput - emit the output file.
bool ObjectLinker::emitOutput(llvm::FileOutputBuffer &Output) {
  return std::error_code() == getWriter()->writeObject(Output);
}

/// postProcessing - do modification after all processes
eld::Expected<void>
ObjectLinker::postProcessing(llvm::FileOutputBuffer &Output) {
  getTargetBackend().applyPluginFragmentReplacements(Output);

  {
    eld::RegisterTimer T("Sync Relocations", "Emit Output File",
                         ThisConfig.getOptions().printTimingStats());
    syncRelocations(Output.getBufferStart());
  }

  {
    eld::RegisterTimer T("Post Process Output File", "Emit Output File",
                         ThisConfig.getOptions().printTimingStats());
    eld::Expected<void> ExpPostProcess =
        getTargetBackend().postProcessing(Output);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpPostProcess);
  }
  return {};
}

void ObjectLinker::syncRelocations(uint8_t *Buffer) {

  // We MUST write relocation by relaxation before those
  // from the inputs because something like R_AARCH64_COPY_INSN
  // must be written before the input relocation overwritten the same
  // location again.
  auto SyncBranchIslandsForOutputSection = [&](OutputSectionEntry *O) -> void {
    for (auto *BI : O->getBranchIslands()) {
      for (auto *Reloc : BI->getRelocations())
        writeRelocationResult(*Reloc, Buffer);
    }
  };
  // sync relocations created by relaxation
  if (ThisConfig.getOptions().getNumThreads() <= 1 ||
      !ThisConfig.isSyncRelocationsMultiThreaded()) {
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_disabled) << "SyncRelocations";
    for (auto *Out :
         ThisModule->getScript().getSectionMap().getOutputSections())
      SyncBranchIslandsForOutputSection(Out);
    // sync linker created internal relocations
    for (auto *R : getTargetBackend().getInternalRelocs()) {
      writeRelocationResult(*R, Buffer);
    }
    for (auto &Input : ThisModule->getObjectList()) {
      syncRelocationResult(Buffer, Input);
    }
  } else {
    eld::plugin::ThreadPool *Pool = ThisModule->getThreadPool();
    if (ThisModule->getPrinter()->traceThreads())
      ThisConfig.raise(Diag::threads_enabled)
          << "SyncRelocations" << ThisConfig.getOptions().getNumThreads();
    // QTOOL-112094: When R_AARCH_COPY_INSN is used, it may point to the same
    // target as other input relocations. Since R_AARCH_COPY_INSN is created for
    // a branch island, it may be written from a different thread than the input
    // relocation. This creates a race condition, which may lead to the result
    // of the input relocation to be overwritten by R_AARCH_COPY_INSN.
    // Therefore, a barrier is needed between writing branch island
    // relocations and input relocations.
    for (auto *Out :
         ThisModule->getScript().getSectionMap().getOutputSections()) {
      Pool->run([&, Out] { SyncBranchIslandsForOutputSection(Out); });
    }
    Pool->wait();
    // sync linker created internal relocations
    for (auto &R : getTargetBackend().getInternalRelocs()) {
      Pool->run([this, R, &Buffer] { writeRelocationResult(*R, Buffer); });
    }
    Pool->wait();
    for (auto &Input : ThisModule->getObjectList()) {
      Pool->run(
          [this, &Buffer, Input] { syncRelocationResult(Buffer, Input); });
    }
    Pool->wait();
  }
}

void ObjectLinker::syncRelocationResult(uint8_t *Data, InputFile *Input) {
  ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(Input);
  if (!ObjFile)
    return;
  for (auto &Sect : ObjFile->getSections()) {
    if (Sect->isBitcode())
      continue;
    ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
    if (!Section->hasRelocData())
      continue;
    if (Section->getKind() != LinkerSectionKind::Internal)
      continue;
    // Skip internal relocation sections.
    if (Section->isRelocationSection())
      continue;
    for (auto &Relocation : Section->getRelocations()) {
      writeRelocationResult(*Relocation, Data);
    }
  }
  ELFFileBase *EObjFile = llvm::dyn_cast<ELFFileBase>(ObjFile);
  if (!EObjFile)
    return;
  for (auto &Rs : EObjFile->getRelocationSections()) {
    if (Rs->isIgnore())
      continue;
    if (Rs->isDiscard())
      continue;

    for (auto &Relocation : Rs->getLink()->getRelocations()) {

      auto SyncOneReloc = [&](class Relocation *Relocation) -> bool {
        // bypass the reloc if the symbol is in the discarded input section
        ResolveInfo *Info = Relocation->getSymInfo();

        if (!Info->getOutputSymbol()->hasFragRef() &&
            ResolveInfo::Section == Info->getType() &&
            ResolveInfo::Undefined == Info->getDesc())
          return false;

        if (Relocation->getTargetRef()
                ->getFragment()
                ->getOwningSection()
                ->isIgnore())
          return false;

        if (Relocation->getTargetRef()
                ->getFragment()
                ->getOwningSection()
                ->isDiscard())
          return false;

        // bypass the relocation with NONE type. This is to avoid overwrite
        // the target result by NONE type relocation if there is a place which
        // has two relocations to apply to, and one of it is NONE type. The
        // result we want is the value of the other relocation result. For
        // example, in .exidx, there are usually an R_ARM_NONE and
        // R_ARM_PREL31 apply to the same place
        if (0x0 == Relocation->getType())
          return false;

        return true;
      };
      uint64_t ModifiedRelocData = 0;
      if (ThisModule->getRelocationDataForSync(Relocation, ModifiedRelocData))
        writeRelocationData(*Relocation, ModifiedRelocData, Data);
      else if (SyncOneReloc(Relocation))
        writeRelocationResult(*Relocation, Data);
    } // for all relocations
  } // for all relocation section
}

void ObjectLinker::writeRelocationResult(Relocation &Reloc, uint8_t *Output) {
  // Certain relocations such as R_RISCV_RELAX and R_RISCV_ALIGN do not
  // really apply. They are way to communicate linker to do certain
  // optimizations. Applying them may overrite the immediate bits based on
  // sequence in which they appear w.r.t. "real" relocation
  if (getTargetBackend().shouldIgnoreRelocSync(&Reloc))
    return;

  writeRelocationData(Reloc, Reloc.getTarget(), Output);
}

void ObjectLinker::writeRelocationData(Relocation &Reloc, uint64_t Data,
                                       uint8_t *Output) {

  if (!Reloc.getTargetRef()->getOutputELFSection()->hasOffset())
    return;

  FragmentRef::Offset Off =
      Reloc.getTargetRef()->getOutputOffset(*ThisModule, ThisConfig);
  if (Off == (FragmentRef::Offset)-1)
    return;

  // get output file offset
  size_t OutOffset =
      Reloc.getTargetRef()->getOutputELFSection()->getOffset() + Off;

  uint8_t *TargetAddr = Output + OutOffset;

  std::memcpy(TargetAddr, &Data,
              Reloc.size(*getTargetBackend().getRelocator()) / 8);
}

static void ltoDiagnosticHandler(const llvm::DiagnosticInfo &DI) {
  ASSERT(SDiagEngineForLto, "sDiagEngineForLTO is not set!!");
  std::string ErrStorage;
  {
    llvm::raw_string_ostream OS(ErrStorage);
    llvm::DiagnosticPrinterRawOStream DP(OS);
    DI.print(DP);
  }
  switch (DI.getSeverity()) {
  case DS_Error: {
    SDiagEngineForLto->raise(Diag::lto_codegen_error) << ErrStorage;
    break;
  }
  case DS_Warning:
    SDiagEngineForLto->raise(Diag::lto_codegen_warning) << ErrStorage;
    break;
  case DS_Note:
    SDiagEngineForLto->raise(Diag::lto_codegen_note) << ErrStorage;
    break;
  case DS_Remark:
    switch (DI.getKind()) {
    case llvm::DK_OptimizationRemark: {
      auto OR = cast<OptimizationRemark>(DI);
      ErrStorage += std::string(" [-Rpass=") + std::string(OR.getPassName()) +
                    std::string("]");
      break;
    }
    case llvm::DK_OptimizationRemarkMissed: {
      auto ORM = cast<OptimizationRemarkMissed>(DI);
      ErrStorage += std::string(" [-Rpass-missed=") +
                    std::string(ORM.getPassName()) + std::string("]");
      break;
    }
    case llvm::DK_OptimizationRemarkAnalysis: {
      auto ORA = cast<OptimizationRemarkAnalysis>(DI);
      ErrStorage += std::string(" [-Rpass-analysis=") +
                    std::string(ORA.getPassName()) + std::string("]");
      break;
    }
    case llvm::DK_OptimizationRemarkAnalysisFPCommute: {
      auto ORAFP = cast<OptimizationRemarkAnalysisFPCommute>(DI);
      ErrStorage += std::string(" [-Rpass-analysis=") +
                    std::string(ORAFP.getPassName()) + std::string("]");
      break;
    }
    case llvm::DK_OptimizationRemarkAnalysisAliasing: {
      auto ORAA = cast<OptimizationRemarkAnalysisAliasing>(DI);
      ErrStorage += std::string(" [-Rpass-analysis=") +
                    std::string(ORAA.getPassName()) + std::string("]");
      break;
    }
    case llvm::DK_MachineOptimizationRemark: {
      auto MOR = cast<MachineOptimizationRemark>(DI);
      ErrStorage += std::string(" [-Rpass=") + std::string(MOR.getPassName()) +
                    std::string("]");
      break;
    }
    case llvm::DK_MachineOptimizationRemarkMissed: {
      auto MORM = cast<MachineOptimizationRemarkMissed>(DI);
      ErrStorage += std::string(" [-Rpass-missed=") +
                    std::string(MORM.getPassName()) + std::string("]");
      break;
    }
    case llvm::DK_MachineOptimizationRemarkAnalysis: {
      auto MORA = cast<MachineOptimizationRemarkAnalysis>(DI);
      ErrStorage += std::string(" [-Rpass-analysis=") +
                    std::string(MORA.getPassName()) + std::string("]");
      break;
    }
    }
    SDiagEngineForLto->raise(Diag::lto_codegen_remark) << ErrStorage;
    break;
  }
}

bool ObjectLinker::runAssembler(std::vector<std::string> &Files,
                                std::string RelocModel,
                                const std::vector<std::string> &FileList) {
  for (unsigned Count = 0; Count != FileList.size(); ++Count) {
    const auto &F = FileList[Count];
    // Some array elements may be empty if LTO did not produce anything for
    // this slot. In that case, do not run assembler but keep incrementing the
    // index.
    if (F.empty())
      continue;
    SmallString<256> OutputFileName;
    auto OS = createLTOTempFile(Count, false, OutputFileName);
    if (!OS)
      return false;
    Files.push_back(std::string(OutputFileName));

    if (!getTargetBackend().ltoCallExternalAssembler(
            F, RelocModel, std::string(OutputFileName)))
      return false;
  }
  return true;
}

std::unique_ptr<llvm::lto::LTO> ObjectLinker::ltoInit(llvm::lto::Config Conf,
                                                      bool CompileToAssembly) {
  // Parse codegen options and pre-initialize the config
  eld::RegisterTimer T("Initialize LTO", "LTO",
                       ThisConfig.getOptions().printTimingStats());
  if (TraceLTO) {
    if (ThisConfig.getOptions().codegenOpts()) {
      std::stringstream Ss;
      for (auto Ai : ThisConfig.getOptions().getCodeGenOptionRange())
        Ss << Ai << " ";
      ThisConfig.raise(Diag::codegen_options)
          << ThisConfig.getTargetOptions().getTriple().str() << Ss.str();
    } else {
      ThisConfig.raise(Diag::codegen_options)
          << ThisConfig.getTargetOptions().getTriple().str() << "none";
    }
  }

  Conf.DiagHandler = ltoDiagnosticHandler;
  if (ThisConfig.getOptions().hasLTOOptRemarksFile()) {
    std::string OptYamlFileName =
        ThisConfig.getOptions().outputFileName() + std::string("-LTO.opt.yaml");
    Conf.RemarksFilename = OptYamlFileName;
    if (ThisConfig.getOptions().hasLTOOptRemarksDisplayHotness())
      Conf.RemarksWithHotness = true;
  }
  std::string Cpu = getTargetBackend().getInfo().getOutputMCPU().str();
  if (!Cpu.empty()) {
    Conf.CPU = Cpu;
    if (TraceLTO)
      ThisConfig.raise(Diag::set_codegen_mcpu) << Cpu;
  }

  Conf.DefaultTriple = ThisConfig.getTargetOptions().getTriple().str();

  if (CompileToAssembly)
    Conf.CGFileType = llvm::CodeGenFileType::AssemblyFile;

  auto Model = ltoCodegenModel();

  Conf.RelocModel = Model.first;

  // If save-temps is enabled, get LTO to write out the module
  // TODO: This will write out *lots* of files at different stages. We may
  // want to curtail this to just two as before (for RegularLTO) and perhaps
  // more for ThinLTO.
  if (TraceLTO || SaveTemps) {
    std::string TempPrefix = getLTOTempPrefix();
    if (llvm::Error E = Conf.addSaveTemps(TempPrefix)) {
      ThisConfig.raise(Diag::lto_cannot_save_temps)
          << llvm::toString(std::move(E));
      return {};
    }
    // FIXME: Output actual file names (this will go with the above TODO).
    ThisConfig.raise(Diag::note_temp_lto_bitcode) << TempPrefix + "*";
    LTOTempPrefix = TempPrefix;
  }

  // Set the number of backend threads to use in ThinLTO
  ThreadPoolStrategy ThinLTOParallelism;
  if (!ThisConfig.getOptions().getThinLTOJobs().empty()) {
    // --thinlto-jobs= overrides --threads=.
    ThinLTOParallelism =
        llvm::hardware_concurrency(ThisConfig.getOptions().getThinLTOJobs());
    ThisConfig.raise(Diag::note_lto_threads)
        << ThisConfig.getOptions().getThinLTOJobs();
  } else {
    unsigned NumThreads = 1;
    if (ThisConfig.getOptions().getThreadsEnabled()) {
      NumThreads = ThisConfig.getOptions().getNumThreads();
      if (!NumThreads)
        NumThreads = std::thread::hardware_concurrency();
      if (!NumThreads)
        NumThreads = 4; // if hardware_concurrency returns 0
      ThisConfig.raise(Diag::note_lto_threads) << NumThreads;
    }
    ThinLTOParallelism = llvm::heavyweight_hardware_concurrency(NumThreads);
  }

  // Initialize the LTO backend
  llvm::lto::ThinBackend Backend =
      llvm::lto::createInProcessThinBackend(ThinLTOParallelism);
  return std::make_unique<llvm::lto::LTO>(
      std::move(Conf), std::move(Backend),
      ThisConfig.getOptions().getLTOPartitions());
}

bool ObjectLinker::finalizeLtoSymbolResolution(
    llvm::lto::LTO &LTO, const std::vector<BitcodeFile *> &BitCodeInputs) {

  eld::RegisterTimer T("Finalize Symbol Resolution", "LTO",
                       ThisConfig.getOptions().printTimingStats());
  bool IsPreserveAllSet = ThisConfig.getOptions().preserveAllLTO();
  bool IsPreserveGlobals = ThisConfig.getOptions().getExportDynamic();

  bool TraceWrap = ThisModule->getPrinter()->traceWrapSymbols();

  std::set<std::string> SymbolsToPreserve;
  std::set<ResolveInfo *> PreserveSyms;

  for (auto &L : ThisModule->getNamePool().getLocals()) {
    if (L->shouldPreserve() || (IsPreserveAllSet && L->isBitCode()))
      PreserveSyms.insert(L);
  }

  // Traverse all the resolveInfo and add the output symbol to output
  for (auto &G : ThisModule->getNamePool().getGlobals()) {
    ResolveInfo *Info = G.getValue();
    // preserve all defined global non-hidden symbol in bitcode when building
    // shared library.
    if (ThisConfig.getOptions().hasShared()) {
      // Symbols with reduced scope in version script must be skipped
      auto SymbolScopes = getTargetBackend().getSymbolScopes();
      const auto &Found = SymbolScopes.find(Info);
      bool DoNotPreserve = Found != SymbolScopes.end() &&
                           Found->second->isLocal() && !Info->isUndef();

      if (Info->isBitCode() &&
          (Info->getDesc() == ResolveInfo::Define ||
           Info->getDesc() == ResolveInfo::Common) &&
          Info->getBinding() != ResolveInfo::Local &&
          (Info->getVisibility() == ResolveInfo::Default ||
           Info->getVisibility() == ResolveInfo::Protected) &&
          !DoNotPreserve) {
        PreserveSyms.insert(Info);
      }
    }
    // preserve all defined global symbol in bitcode when building
    // relocatable.
    if (ThisConfig.isLinkPartial()) {
      if (Info->isBitCode() &&
          (Info->getDesc() == ResolveInfo::Define ||
           Info->getDesc() == ResolveInfo::Common) &&
          Info->getBinding() != ResolveInfo::Local)
        Info->shouldPreserve(true);
    }
    if (Info->shouldPreserve() ||
        ((IsPreserveAllSet || IsPreserveGlobals) && Info->isBitCode())) {
      if (Info->getOutputSymbol() &&
          !(GCHasRun && Info->getOutputSymbol()->shouldIgnore()))
        PreserveSyms.insert(Info);
      else if (TraceLTO)
        ThisConfig.raise(Diag::note_not_preserving_symbol)
            << Info->getNameData();
    }
    if (Info->isBitCode() && Info->isCommon() &&
        ThisModule->getScript().getLinkerScriptHasSectionsCommand()) {
      // never internalize common symbols.
      ThisModule->recordCommon(Info->getNameData(), Info->getResolvedOrigin());
      if (TraceLTO)
        ThisConfig.raise(Diag::note_preserving_common)
            << Info->getNameData() << "COMMON"
            << Info->getResolvedOrigin()->getInput()->decoratedPath();
      PreserveSyms.insert(Info);
    }
    if (!(GCHasRun && Info->getOutputSymbol()->shouldIgnore())) {
      std::vector<ScriptSymbol *> &DynListSyms =
          ThisModule->getDynamicListSymbols();
      for (auto &Pattern : DynListSyms) {
        if (Pattern->matched(*Info)) {
          PreserveSyms.insert(Info);
          if (TraceLTO)
            ThisConfig.raise(Diag::preserve_dyn_list_sym)
                << Info->getNameData();
        }
      }
    }
    // Wrapped functions using --wrap need to be preserved as well
    if (Info->isBitCode() && !ThisConfig.getOptions().getRenameMap().empty()) {
      llvm::StringMap<std::string>::iterator RenameSym =
          ThisConfig.getOptions().getRenameMap().find(Info->getNameData());
      if (ThisConfig.getOptions().getRenameMap().end() != RenameSym) {
        if (TraceLTO || TraceWrap)
          ThisConfig.raise(Diag::preserve_wrap) << Info->getNameData();
        PreserveSyms.insert(Info);
        ResolveInfo *Wrapper =
            ThisModule->getNamePool().findInfo(RenameSym->second);
        if (Wrapper && Wrapper->isBitCode()) {
          PreserveSyms.insert(Wrapper);
          if (TraceLTO || TraceWrap)
            ThisConfig.raise(Diag::preserve_wrap) << Wrapper->getNameData();
        }
      }
    }
  }

  // Symbols that are preserved from Bitcode files are set to be used.
  for (auto &S : PreserveSyms) {
    InputFile *ResolvedOrigin = S->getResolvedOrigin();
    if (ResolvedOrigin)
      ResolvedOrigin->setUsed(true);
    SymbolsToPreserve.insert(S->getNameData());
  }
  if (ThisConfig.getOptions().preserveSymbolsLTO()) {
    for (auto Sym : ThisConfig.getOptions().getPreserveList())
      SymbolsToPreserve.insert(Sym);
  }
  /// Prevailing = False
  /// The linker has not chosen the definition, and compiler can be free to
  /// discard this symbol.

  /// FinalDefinitionInLinkageUnit = True
  /// The definition of this symbol is unpreemptable at runtime and is known
  /// to be in this linkage unit.

  /// VisibleToRegularObj = True
  /// The definition of this symbol is visible outside of the LTO unit.

  /// LinkerRedefined = True
  /// Linker redefined version of the symbol which appeared in --wrap or
  /// --defsym linker option.

  bool HasSectionsCmd =
      ThisModule->getScript().getLinkerScriptHasSectionsCommand();
  std::unordered_set<std::string> PrevailingGlobalSymbols;
  for (BitcodeFile *Inp : BitCodeInputs) {
    for (auto [Index, Sym] : llvm::enumerate(Inp->getInputFile().symbols())) {
      if (Sym.isUndefined())
        continue;
      LDSymbol *InputSym = Inp->getSymbol(Index);
      ResolveInfo *Info = InputSym ? InputSym->getResolveInfo() : nullptr;
      if (!Info && (Sym.isGlobal() || Sym.isWeak()))
        Info = ThisModule->getNamePool().findInfo(Sym.getName().str());
      if (!Info || Info->getResolvedOrigin() != Inp ||
          Info->getBinding() == ResolveInfo::Local)
        continue;
      PrevailingGlobalSymbols.insert(Sym.getName().str());
    }
  }

  std::unordered_set<std::string> PrevailingLocalSymbols;

  // Add the input files
  for (BitcodeFile *Inp : BitCodeInputs) {

    // Compute the LTO resolutions
    std::vector<llvm::lto::SymbolResolution> LTOResolutions;
    for (auto [Index, Sym] : llvm::enumerate(Inp->getInputFile().symbols())) {

      // Only needed: name, isCommon, isUndefined

      llvm::lto::SymbolResolution LTORes;

      LDSymbol *InputSym = Inp->getSymbol(Index);
      ResolveInfo *Info = InputSym ? InputSym->getResolveInfo() : nullptr;
      if (!Info && (Sym.isGlobal() || Sym.isWeak()))
        Info = ThisModule->getNamePool().findInfo(Sym.getName().str());

      if (!Info) {
        if (Sym.isGlobal() || Sym.isWeak())
          llvm_unreachable("Global or weak LTO symbol not in namepool");

        // Local symbols that the plugin did not register cannot be resolved
        // against other input files. Keep definitions prevailing in their
        // own module, including unnamed module-asm symbols.
        LTORes.Prevailing = !Sym.isUndefined() || Sym.getName().empty();
        LTOResolutions.push_back(LTORes);
        continue;
      }

      if (!Sym.isUndefined()) {

        // If this definition is chosen, set the prevailing property.
        if (Info->getResolvedOrigin() == Inp) {
          // LTO's GlobalResolutions map is keyed by symbol name. Local IR
          // symbols may have the same name in different bitcode files, so only
          // one of them can be reported as prevailing for that map.
          // Empty-name asm symbols are module-asm placeholders. They are not
          // entered in LTO's GlobalResolutions map, and marking duplicate
          // ones non-prevailing makes LTO emit invalid ".lto_discard , ..."
          // asm.
          bool IsLocalSymbol = Info->getBinding() == ResolveInfo::Local;
          LTORes.Prevailing =
              !IsLocalSymbol || Sym.getName().empty() ||
              (!PrevailingGlobalSymbols.count(Sym.getName().str()) &&
               PrevailingLocalSymbols.insert(Sym.getName().str()).second);
        }
        // If a symbol needs to be preserved, because its being referenced
        // from regular object files, set the VisibletoRegularObj property
        // appropriately.
        if (SymbolsToPreserve.count(Sym.getName().str())) {
          if (TraceLTO)
            ThisConfig.raise(Diag::note_preserve_symbol) << Sym.getName();
          LTORes.VisibleToRegularObj = true;
        }

        // Resolution of bitcode wrappers happen in post LTO phase in ELF.
        // If wrappers are defined in Bitcode and only referred in ELF
        // we have an unpreserved wrapper definition that needs to be
        // preserved. This definition is renamed when native object is
        // resolved.
        llvm::StringRef WrapSymbolName = Sym.getName();
        if (WrapSymbolName.starts_with("__wrap_") ||
            WrapSymbolName.starts_with("__real_"))
          WrapSymbolName = WrapSymbolName.drop_front(7);
        llvm::StringMap<std::string>::iterator RenameSym =
            ThisConfig.getOptions().getRenameMap().find(WrapSymbolName);
        if (Sym.isGlobal() && Info->getResolvedOrigin() == Inp &&
            ThisConfig.getOptions().getRenameMap().end() != RenameSym) {
          LTORes.Prevailing = true;
          LTORes.VisibleToRegularObj = true;
          if (TraceLTO || TraceWrap)
            ThisConfig.raise(Diag::preserve_wrapper_def) << Sym.getName();
          // If the symbol is part of --wrap mechanism, mark it as linker
          // renamed
          // and save its binding. Post LTO phase will restore the binding to
          // this
          // original value.
          if (Info->isDefine()) {
            LTORes.LinkerRedefined = true;
            ThisModule->saveWrapSymBinding(Info->getNameData(),
                                           Info->getBinding());
          }
        }

        // Preserve all commons if there is a linker script. This is
        // not ideal, but if we do not preserve a common global, it will be
        // internalized. In LTO with linker scripts, we will then have no
        // section information (apart from the pseudo-section COMMON) for that
        // variable. We could notify the user if a common moves to a regular
        // section due to internalization, but this might require changes to
        // their linker script.
        if (HasSectionsCmd && Sym.isCommon())
          LTORes.VisibleToRegularObj = true;

        if (ThisConfig.getOptions().hasLocalSymbolsInLTOInputs() &&
            HasSectionsCmd && Info->getResolvedOrigin() == Inp) {
          if (Section *InputSection = Inp->getInputSectionForSymbol(*Info)) {
            if (RuleContainer *Rule =
                    InputSection->getMatchedLinkerScriptRule();
                Rule && Rule->isEntry())
              LTORes.VisibleToRegularObj = true;
            if (OutputSectionEntry *OutSection =
                    InputSection->getOutputSection())
              LTORes.OutputSectionName = OutSection->getName();
          }
        }

        // This copies the behavior of the gold plugin.
        if (!Info->isDyn() && !Info->isUndef() &&
            (ThisConfig.isNonPIEExecutable() ||
             ThisConfig.getOptions().isPIE() ||
             Info->getVisibility() != ResolveInfo::Default))
          LTORes.FinalDefinitionInLinkageUnit = true;
      }

      if (TraceLTO)
        ThisConfig.raise(Diag::lto_resolution)
            << Sym.getName() << LTORes.Prevailing << LTORes.VisibleToRegularObj
            << LTORes.FinalDefinitionInLinkageUnit
            << (Info ? Info->getResolvedOrigin()->getInput()->decoratedPath()
                     : "N/A")
            << LTORes.LinkerRedefined;

      LTOResolutions.push_back(LTORes);
    }

    if (TraceLTO)
      ThisConfig.raise(Diag::adding_module) << Inp->getInput()->decoratedPath();

    if (llvm::Error E = LTO.add(Inp->takeLTOInputFile(), LTOResolutions)) {
      ThisConfig.raise(Diag::fatal_lto_merge_error)
          << llvm::toString(std::move(E));
      ThisModule->setFailure(true);
      return false;
    }
  }

  return true;
}

void ObjectLinker::addTempFilesToTar(size_t MaxTasks) {
  if (!SaveTemps)
    return;
  std::vector<std::string> Suffix = {".0.preopt.bc",      ".1.promote.bc",
                                     ".2.internalize.bc", ".3.import.bc",
                                     ".4.opt.bc",         ".5.precodegen.bc"};
  auto Prefix = ThisConfig.getOptions().outputFileName();
  Prefix += ".llvm-lto.";
  // not a bitcode file but should probably be placed in Bitcode category
  addInputFileToTar(Prefix + "resolution.txt", eld::MappingFile::Kind::Bitcode);
  for (size_t Task = 0; Task <= MaxTasks; ++Task)
    for (auto &S : Suffix)
      addInputFileToTar(Prefix + llvm::utostr(Task) + S,
                        eld::MappingFile::Kind::Bitcode);
}

void ObjectLinker::addLTOOutputToTar() {
  if (!ThisModule->getOutputTarWriter())
    return;
  for (auto &Ipt : LTOELFFiles) {
    eld::InputFile *IptFile = Ipt->getInputFile();
    IptFile->setMappedPath(Ipt->getName());
    IptFile->setMappingFileKind(eld::MappingFile::Kind::ObjectFile);
    ThisModule->getOutputTarWriter()->addInputFile(IptFile,
                                                   /*isLTO*/ true);
  }
}

bool ObjectLinker::doLto(llvm::lto::LTO &LTO, bool CompileToAssembly) {
  eld::RegisterTimer T("Invoke LTO", "LTO",
                       ThisConfig.getOptions().printTimingStats());
  // Run LTO
  std::vector<std::string> Files;
  bool KeepLTOOutput =
      SaveTemps || ThisModule->getLinker()->getLinkerDriver()->isRunLTOOnly();

  auto AddStream = [&](size_t Task, const Twine &ModuleName)
      -> llvm::Expected<std::unique_ptr<llvm::CachedFileStream>> {
    SmallString<256> ObjFileName;
    auto OS = createLTOTempFile(Task, CompileToAssembly, ObjFileName);
    if (!OS) {
      ThisModule->setFailure(true);
      return OS.takeError();
    }

    assert(Files[Task].empty() && "LTO task already produced an output!");
    Files[Task] = std::string(ObjFileName);
    return std::make_unique<llvm::CachedFileStream>(std::move(*OS));
  };

  // Callback to add a file from the cache
  auto AddBuffer = [&](size_t Task, const Twine &ModuleName,
                       std::unique_ptr<MemoryBuffer> MB) {
    auto S = AddStream(Task, ModuleName);
    if (!S)
      report_fatal_error(Twine("unable to add memory buffer: ") +
                         toString(S.takeError()));
    *(*S)->OS << MB->getBuffer();
    if (Error Err = (*S)->commit())
      report_fatal_error(std::move(Err));
  };

  llvm::FileCache ThinLTOCache;
  std::string CacheDirectory;
  if (ThisConfig.getOptions().isLTOCacheEnabled()) {
    if (ThisConfig.getOptions().getLTOCacheDirectory().empty())
      CacheDirectory =
          (llvm::Twine(ThisConfig.getOptions().outputFileName() + ".ltocache"))
              .str();
    else
      CacheDirectory = ThisConfig.getOptions().getLTOCacheDirectory().str();

    llvm::Expected<llvm::FileCache> LC =
        llvm::localCache("ThinLTO", "Thin", CacheDirectory, AddBuffer);

    if (!LC) {
      ThisConfig.raise(Diag::fatal_lto_cache_error)
          << CacheDirectory << llvm::toString(LC.takeError());
      ThisModule->setFailure(true);
      return false;
    }
    if (TraceLTO)
      ThisConfig.raise(Diag::note_lto_cache) << CacheDirectory;

    ThinLTOCache = *LC;
  }

  if (ThisConfig.getOptions().hasLTOOutputFile()) {
    for (auto &F : ThisConfig.getOptions().ltoOutputFile()) {
      ThisConfig.raise(Diag::using_lto_output_file) << F;
      Files.push_back(F);
    }
  } else {
    std::vector<std::string> LTOAsmInput;
    if (!ThisConfig.getOptions().hasLTOAsmFile()) {
      // Create a separate file for each task, which they will access by its
      // index.
      Files.resize(LTO.getMaxTasks());
      if (llvm::Error E = LTO.run(AddStream, ThinLTOCache)) {
        ThisConfig.raise(Diag::fatal_no_codegen_compile)
            << llvm::toString(std::move(E));
        ThisModule->setFailure(true);
        return false;
      }
      if (CompileToAssembly) {
        // AddStream adds the LTO output files to 'Files', but in this case
        // they're just the input files to the assembler so we need to move them
        // to their own array. ltoRunAssembler will add the assembled objects to
        // files.
        // "Files" may contain holes when LTO does not run for some tasks. For
        // example, in thin LTO the merged object may not be written. Keep the
        // holes so file names in assembler are in sync with "Files".
        LTOAsmInput = std::move(Files);
        if (!KeepLTOOutput)
          std::copy_if(LTOAsmInput.begin(), LTOAsmInput.end(),
                       std::back_inserter(FilesToRemove),
                       [](const std::string &F) { return !F.empty(); });
      }
      // Remove unused file slots.
      llvm::erase_if(Files, [](const std::string &X) { return X.empty(); });
    } else {
      for (const auto &F : ThisConfig.getOptions().ltoAsmFile()) {
        ThisConfig.raise(Diag::using_lto_asm_file) << F;
        LTOAsmInput.push_back(F);
      }
    }
    if (!ThisModule->getLinker()->getLinkerDriver()->isRunLTOOnly() &&
        !LTOAsmInput.empty()) {
      if (!runAssembler(Files, ltoCodegenModel().second, LTOAsmInput)) {
        ThisConfig.raise(Diag::lto_codegen_error) << "Assembler error occurred";
        ThisModule->setFailure(true);
        return false;
      }
    }
    if (!KeepLTOOutput && !ThisConfig.getOptions().getLTOObjPath())
      FilesToRemove.insert(FilesToRemove.end(), Files.begin(), Files.end());
  }
  if (!ThisConfig.getDiagEngine()->diagnose()) {
    if (ThisModule->getPrinter()->isVerbose())
      ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }

  //  if (!ctx.arg.ltoObjPath.empty()) {
  //    saveBuffer(buf[0].second, ctx.arg.ltoObjPath);
  //    for (unsigned i = 1; i != maxTasks; ++i)
  //      saveBuffer(buf[i].second, ctx.arg.ltoObjPath + Twine(i));
  //  }

  // Add the generated object files into the InputBuilder structure
  for (auto &F : Files) {
    LtoObjects.push_back(F);
    if (SaveTemps)
      ThisConfig.raise(Diag::note_temp_lto_object) << F;
  }
  addTempFilesToTar(LTO.getMaxTasks());
  return true;
}

namespace {

void processCodegenOptions(
    llvm::iterator_range<std::vector<std::string>::const_iterator> CmdOpts,
    llvm::lto::Config &Conf, std::vector<std::string> &UserArgs) {

  for (const std::string &Arg : CmdOpts) {
    // Options coming from the linker may not be tokenized, so we need to
    // split them into individual options.
    for (std::pair<StringRef, StringRef> O = getToken(Arg); !O.first.empty();
         O = getToken(O.second)) {

      if (O.first.starts_with("-O")) {
        auto ParsedCGOptLevel =
            llvm::StringSwitch<std::optional<CodeGenOptLevel>>(
                O.first.substr(2))
                .Case("s", CodeGenOptLevel::Default)
                .Case("z", CodeGenOptLevel::Default)
                .Case("g", CodeGenOptLevel::Less)
                .Case("0", CodeGenOptLevel::None)
                .Case("1", CodeGenOptLevel::Less)
                .Case("2", CodeGenOptLevel::Default)
                .Case("3", CodeGenOptLevel::Aggressive)
                .Default(std::nullopt);
        if (ParsedCGOptLevel) {
          Conf.OptLevel = static_cast<unsigned>(*ParsedCGOptLevel);
          Conf.CGOptLevel = *ParsedCGOptLevel;
        } else
          llvm::errs()
              << "LTOCodeGenOptions: Ignoring invalid opt level " // TODO
              << O.first << "\n";
      } else if (O.first.starts_with("debug-pass-manager") ||
                 O.first.starts_with("-debug-pass-manager")) {
        // TODO: Clean up compiler code that uses "debug-pass-manager".
        // The compiler also passes all kinds of options in codegen=,
        // even those that are not codegen options. That's why we
        // have to special case these here.
        Conf.DebugPassManager = true;
      } else if (O.first.consume_front("-mcpu=")) {
        Conf.CPU = O.first.str();
      } else if (O.first.consume_front("-mattr=")) {
        Conf.MAttrs.push_back(O.first.str());
      } else
        UserArgs.push_back(O.first.str());
    }
  }
}

} // namespace

void ObjectLinker::setLTOPlugin(plugin::LinkerPlugin &LTOPlugin) {
  this->LTOPlugin = &LTOPlugin;
}

bool ObjectLinker::createLTOObject(void) {
  std::vector<BitcodeFile *> BitCodeInputs;
  std::vector<InputFile *> AllInputs;

  eld::Module::const_obj_iterator Input, InEnd = ThisModule->objEnd();
  for (Input = ThisModule->objBegin(); Input != InEnd; ++Input) {
    if ((*Input)->isBitcode()) {
      BitCodeInputs.push_back(llvm::dyn_cast<eld::BitcodeFile>(*Input));
    }
    // Dont assign output sections to input files that are specified
    // with just symbols
    if ((*Input)->getInput()->getAttribute().isJustSymbols())
      continue;
    AllInputs.push_back(*Input);
  }

  if (!BitCodeInputs.size())
    return true;
  {
    eld::RegisterTimer T("Assign Output sections to Bitcode sections and ELF",
                         "LTO", ThisConfig.getOptions().printTimingStats());
    // Centralize assigning output sections.
    assignOutputSections(AllInputs);
  }

  llvm::lto::Config Conf;
  std::vector<std::string> Options;
  processCodegenOptions(ThisConfig.getOptions().getCodeGenOptionRange(), Conf,
                        Options);

  if (!ThisModule->getLinker()->getLinkerDriver()->processLTOOptions(Conf,
                                                                     Options))
    return false;

  getTargetBackend().AddLTOOptions(Options);

  if (LTOPlugin)
    LTOPlugin->ModifyLTOOptions(Conf, Options);

  // Config.MllvmArgs are ignored, call cl::parseCommandLineOptions instead.
  std::vector<const char *> CodegenArgv(1, "LTOCodeGenOptions");
  for (const std::string &Arg : Options)
    CodegenArgv.push_back(Arg.c_str());
  // libraryOptions must outlive Conf and the LTO object created below.
  cl::LibraryOptionsContext libraryOptions;
  std::string Err;
  raw_string_ostream OS(Err);
  if (!cl::parseCommandLineOptions(libraryOptions,
                                   llvm::codegen::getToolOptions(), CodegenArgv,
                                   "", &OS)) {
    ThisConfig.raise(Diag::lto_codegen_error) << StringRef(Err);
    return false;
  }

  Conf.LibraryOptions = &libraryOptions;
  Conf.Options = llvm::codegen::getTargetOptions(
      libraryOptions, ThisConfig.getTargetOptions().getTriple());

  if (ThisModule->getLinker()->getLinkerDriver()->isRunLTOOnly() &&
      Conf.CGFileType == CodeGenFileType::AssemblyFile)
    Conf.Options.MCOptions.AsmVerbose = true;

  if (LTOPlugin) {

    // TODO: Why do we read all relocations here? Get rid of?
    if (!readRelocations())
      return false;

    LTOPlugin->ActBeforeLTO(Conf);
  }

  PrepareDiagEngineForLTO PrepareDiagnosticsForLto(ThisConfig.getDiagEngine());

  // CGFileType may have been set to AssemblyFile by `--lto-emit-asm`.
  bool CompileToAssembly = Conf.CGFileType == CodeGenFileType::AssemblyFile ||
                           getTargetBackend().ltoNeedAssembler();
  if (ThisModule->getLinker()->getLinkerDriver()->isRunLTOOnly() &&
      !CompileToAssembly) {
    Conf.PreCodeGenModuleHook = [this](size_t Task, const llvm::Module &M) {
      if (auto os = createLTOOutputFile())
        WriteBitcodeToFile(M, *os, false);
      return false;
    };
  }
  std::unique_ptr<llvm::lto::LTO> LTO =
      ltoInit(std::move(Conf), CompileToAssembly);
  if (!LTO)
    return false;

  if (!finalizeLtoSymbolResolution(*LTO, BitCodeInputs))
    return false;

  if (!doLto(*LTO, CompileToAssembly)) {
    ThisModule->setFailure(true);
    return false;
  }
  return true;
}

void ObjectLinker::beginPostLTO() {
  TextLayoutPrinter *Printer = ThisModule->getTextMapPrinter();
  if (Printer) {
    Printer->addLayoutMessage("Pre-LTO Map records\n");
    Printer->printArchiveRecords(*ThisModule);
    Printer->printInputActions();
    Printer->clearInputRecords();
    Printer->addLayoutMessage("Post-LTO Map records");
  }
  if (ThisConfig.getOptions().getCref())
    getTargetBackend().printCref(PostLTOPhase);
  PostLTOPhase = true;
}

bool ObjectLinker::insertPostLTOELF() {
  if (LtoObjects.empty())
    return true;

  eld::Module::obj_iterator Obj, BitcodeObj, ObjEnd = ThisModule->objEnd();

  InputFile *BitcodeObject = nullptr;
  for (Obj = ThisModule->objBegin(); Obj != ObjEnd; ++Obj) {
    if ((*Obj)->isBitcode()) {
      if (!BitcodeObject) {
        BitcodeObject = (*Obj);
        BitcodeObj = Obj;
        // FIXME: break can be added here!
      }
    }
  }

  assert(BitcodeObj != ObjEnd);

  for (auto &Ltoobj : LtoObjects) {
    sys::fs::Path Path = Ltoobj;
    Input *In =
        ThisModule->getIRBuilder()->getInputBuilder().createInput(Ltoobj);
    if (!In->resolvePath(ThisConfig)) {
      ThisModule->setFailure(true);
      return false;
    }
    InputFile *I = InputFile::create(In, ThisConfig.getDiagEngine());
    if (I->getKind() == InputFile::ELFObjFileKind) {
      // FIXME: We should convert all llvm::dyn_cast which should always be
      // successful to llvm::cast.
      ELFObjectFile *ELFObj = llvm::dyn_cast<ELFObjectFile>(I);
      ELFObj->setLTOObject();
      bool ELFOverridenWithBC = false;
      eld::Expected<bool> ExpParseFile =
          getRelocObjParser()->parseFile(*I, ELFOverridenWithBC);
      ASSERT(!ELFOverridenWithBC, "Invalid ELF override to BC operation!");
      // Currently, we have to consider two cases:
      // expParseFile returns an error: In this case, we report the error and
      // return false.
      // expParseFile returns false: Reading failed but we do not
      // have error info available. In this case, we just return false.
      // There should ideally be no case when reading fails but there is no
      // error information available. All such cases must be removed.
      if (!ExpParseFile)
        ThisConfig.raiseDiagEntry(std::move(ExpParseFile.error()));
      if (!ExpParseFile.has_value() || !ExpParseFile.value()) {
        return false;
      }
      In->setInputFile(I);
    } else {
      // Issue an error if the object is not recognized.
      ThisConfig.raise(Diag::err_unrecognized_input_file)
          << In->decoratedPath()
          << ThisConfig.getTargetOptions().getTriple().str();
      ThisModule->setFailure(true);
      return false;
    }
    if (TraceLTO)
      ThisConfig.raise(Diag::note_insert_object) << In->getResolvedPath();

    if (!ThisConfig.getDiagEngine()->diagnose()) {
      if (ThisModule->getPrinter()->isVerbose())
        ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
      return false;
    }

    LTOELFFiles.push_back(std::move(In));
  }

  addLTOOutputToTar();

  std::vector<InputFile *> Ltoobjectfiles;
  for (auto &Elffile : LTOELFFiles)
    Ltoobjectfiles.push_back(Elffile->getInputFile());

  ThisModule->insertLTOObjects(BitcodeObj, Ltoobjectfiles);

  if (!ThisModule->getScript().getLinkerScriptHasSectionsCommand())
    return true;

  llvm::StringMap<InputFile *> MSectionWithOldInputMap;
  // Record the section and the map that contains the old input for a section.
  for (auto &Elffile : Ltoobjectfiles) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(Elffile);
    for (auto &Sect : ObjFile->getSections()) {
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      if (Section->hasOldInputFile())
        MSectionWithOldInputMap[Section->getName()] =
            Section->getOldInputFile();
    }
  }
  // If a section appears with the same name, then associate the same input
  // for the section that contains the old symbol too.
  for (auto &Elffile : Ltoobjectfiles) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(Elffile);
    for (auto &Sect : ObjFile->getSections()) {
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      // If the section already has an old input associated with it, move on.
      if (Section->getOldInputFile())
        continue;
      // Very important to note, that sections that are not tracked and that
      // sections that have the same name will be assigned the same input.
      auto OldInput = MSectionWithOldInputMap.find(Section->getName());
      if (OldInput == MSectionWithOldInputMap.end())
        continue;
      ObjFile->setOldInputFile(*Section, OldInput->second);
    }
  }
  return true;
}

// Get the codegen model for LTO.
std::pair<std::optional<llvm::Reloc::Model>, std::string>
ObjectLinker::ltoCodegenModel() const {
  // Only
  // Non static builds, Shared library builds or PIE builds will set the LTO
  // Codegen model to be Dynamic.
  if ((!ThisConfig.isStaticLink() && !ThisConfig.isNonPIEExecutable()) ||
      ThisConfig.isSharedLibraryOrPIE() || ThisConfig.getOptions().isPIE()) {
    if (TraceLTO)
      ThisConfig.raise(Diag::lto_code_model) << "Dynamic";
    return std::make_pair(llvm::Reloc::PIC_, "pic");
  }
  // -frwpi, -fropi
  if (ThisConfig.getOptions().hasRWPI() && ThisConfig.getOptions().hasROPI()) {
    if (TraceLTO)
      ThisConfig.raise(Diag::lto_code_model) << "ROPI, RWPI";
    return std::make_pair(llvm::Reloc::ROPI_RWPI, "ropi-rwpi");
  }
  // -frwpi
  if (ThisConfig.getOptions().hasRWPI()) {
    if (TraceLTO)
      ThisConfig.raise(Diag::lto_code_model) << "RWPI";
    return std::make_pair(llvm::Reloc::RWPI, "rwpi");
  }
  // --fropi
  if (ThisConfig.getOptions().hasROPI()) {
    if (TraceLTO)
      ThisConfig.raise(Diag::lto_code_model) << "ROPI";
    return std::make_pair(llvm::Reloc::ROPI, "ropi");
  }
  // If the relocation model is static (the default),
  // we'll let LLVM decide which RelocModel to use based on the "PIC Level"
  // module flag which is set if -fPIC was specified during bitcode
  // compilation. This allows partial linking of -fPIC code with LTO.
  if (TraceLTO)
    ThisConfig.raise(Diag::lto_code_model) << "Auto Detect (Default: Static)";
  return std::make_pair(std::nullopt, "static");
}

bool ObjectLinker::runSectionIteratorPlugin() {
  ObjectBuilder Builder(ThisConfig, *ThisModule);
  std::vector<InputFile *> Inputs;
  std::vector<ELFSection *> EntrySections;
  getInputs(Inputs);
  Builder.initializePluginsAndProcess(Inputs,
                                      plugin::Plugin::Type::SectionIterator);

  Builder.reAssignOutputSections(/*LW=*/nullptr);
  return true;
}

void ObjectLinker::addInputFileToTar(InputFile *Ipt, MappingFile::Kind K) {
  auto *OutputTar = ThisModule->getOutputTarWriter();
  if (!OutputTar || !Ipt)
    return;
  if (Ipt->isInternal())
    return;
  if (Ipt->getInput()->isArchiveMember())
    return;
  Input *I = Ipt->getInput();
  std::string MappedPath = I->getName();
  // The leading ':' is the -l: namespec spelling, not part of the library
  // name. Do not preserve it in mapping.ini or it will become part of the
  // DT_NEEDED name when the reproduce response is replayed.
  if (I->getInputType() == Input::Namespec && !MappedPath.empty() &&
      MappedPath.front() == ':')
    MappedPath.erase(0, 1);
  Ipt->setMappedPath(std::move(MappedPath));
  Ipt->setMappingFileKind(K);
  OutputTar->addInputFile(Ipt, /*isLTO*/ false);
}

bool ObjectLinker::readAndProcessInput(Input *Input, bool IsPostLto) {
  if (Input->isInternal())
    return true;
  if (!Input->getSize())
    ThisConfig.raise(Diag::input_file_has_zero_size) << Input->decoratedPath();
  LayoutInfo *layoutInfo = ThisModule->getLayoutInfo();
  std::string Path = Input->getResolvedPath().getNativePath();

  InputFile *CurInput = Input->getInputFile();
  if (!CurInput) {
    InputFile *I = InputFile::create(Input, ThisConfig.getDiagEngine());
    if (!I) {
      ThisConfig.raise(Diag::err_unrecognized_input_file)
          << Input->getResolvedPath()
          << ThisConfig.getTargetOptions().getTriple().str();
      ThisModule->setFailure(true);
      return false;
    }
    CurInput = I;
    Input->setInputFile(I);
  }
  if (CurInput->shouldSkipFile()) {
    if (layoutInfo) {
      layoutInfo->recordInputActions(LayoutInfo::Skipped, Input);
    }
    return true;
  }
  if (CurInput->isBinaryFile()) {
    eld::RegisterTimer T("Read ELF Executable Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(InputFile::InputFileKind::BinaryFileKind);
    addInputFileToTar(CurInput, eld::MappingFile::Kind::ObjectFile);
    PluginManager &PM = ThisModule->getPluginManager();
    if (!PM.callVisitInputHook(*CurInput))
      return false;
    eld::Expected<void> ExpParseFile =
        getBinaryFileParser()->parseFile(*CurInput);
    if (!ExpParseFile) {
      ThisConfig.raiseDiagEntry(std::move(ExpParseFile.error()));
      return false;
    }
    ThisModule->getObjectList().push_back(CurInput);
  } else if (CurInput->getKind() == InputFile::ELFExecutableFileKind) {
    if (!CurInput->getInput()->getAttribute().isJustSymbols()) {
      ThisConfig.raise(Diag::error_executable_requires_just_symbols)
          << Input->getResolvedPath();
      ThisModule->setFailure(true);
      return false;
    }
    eld::RegisterTimer T("Read ELF Executable Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    if (!isBackendInitialized()) {
      // Infer machine for selecting backend
      eld::Expected<uint16_t> Machine =
          getELFExecObjParser()->getMachine(*CurInput);
      if (!Machine) {
        ThisConfig.raiseDiagEntry(std::move(Machine.error()));
        return false;
      }
      llvm::cast<ObjectFile>(CurInput)->setMachine(*Machine);
      if (!initializeTarget(CurInput))
        return false;
    }
    eld::Expected<bool> ExpParseFile =
        getELFExecObjParser()->parseFile(*CurInput);
    if (!ExpParseFile)
      ThisConfig.raiseDiagEntry(std::move(ExpParseFile.error()));
    if (!ExpParseFile.has_value() || !ExpParseFile.value()) {
      ThisModule->setFailure(true);
      return false;
    }
    addInputFileToTar(CurInput, eld::MappingFile::Kind::ObjectFile);
  } else if (CurInput->getKind() == InputFile::ELFObjFileKind) {
    eld::RegisterTimer T("Read ELF Object Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    bool ELFOverridenWithBC = false;

    if (!isBackendInitialized()) {
      // Infer machine for selecting backend
      eld::Expected<uint16_t> Machine =
          getRelocObjParser()->getMachine(*CurInput);
      if (!Machine) {
        ThisConfig.raiseDiagEntry(std::move(Machine.error()));
        return false;
      }
      llvm::cast<ObjectFile>(CurInput)->setMachine(*Machine);
      if (!initializeTarget(CurInput))
        return false;
    }

    eld::Expected<bool> ExpParseFile =
        getRelocObjParser()->parseFile(*CurInput, ELFOverridenWithBC);
    // Currently, we have to consider two cases:
    // expParseFile returns an error: In this case, we report the error and
    // return false.
    // expParseFile returns false: Reading failed but we do not
    // have error info available. In this case, we just return false.
    // There should ideally be no case when reading fails but there is no
    // error information available. All such cases must be removed.
    if (!ExpParseFile)
      ThisConfig.raiseDiagEntry(std::move(ExpParseFile.error()));
    if (!ExpParseFile.has_value() || !ExpParseFile.value()) {
      ThisModule->setFailure(true);
      return false;
    }
    if (ELFOverridenWithBC) {
      return readAndProcessInput(Input, IsPostLto);
    }
    CurInput->setToSkip();
    ThisModule->getObjectList().push_back(CurInput);
    addInputFileToTar(CurInput, eld::MappingFile::Kind::ObjectFile);
  } else if (CurInput->getKind() == InputFile::BitcodeFileKind) {
    eld::RegisterTimer T("Read Bitcode Object Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    if (IsPostLto)
      return true;
    CurInput->setToSkip();
    // LTO is needed.
    ThisModule->setLTONeeded();
    addInputFileToTar(CurInput, MappingFile::Bitcode);
    PluginManager &PM = ThisModule->getPluginManager();
    if (!PM.callVisitInputHook(*CurInput))
      return false;
    if (!getBitcodeReader()->readInput(*CurInput, LTOPlugin))
      return false;
    if (!isBackendInitialized()) {
      if (!initializeTarget(CurInput))
        return false;
    }

    ThisModule->getObjectList().push_back(CurInput);
  } else if (CurInput->getKind() == InputFile::ELFSymDefFileKind) {
    eld::RegisterTimer T("Read SymDef Object Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    if (!ThisConfig.isNonPIEExecutable()) {
      ThisConfig.raise(Diag::symdef_incompatible_option);
      return false;
    }
    addInputFileToTar(CurInput, eld::MappingFile::Kind::SymDef);
    CurInput->setToSkip();
    PluginManager &PM = ThisModule->getPluginManager();
    if (!PM.callVisitInputHook(*CurInput))
      return false;
    // Just to make it simple, I just added template code.
    if (!getSymDefReader()->readHeader(*CurInput, IsPostLto))
      return false;
    if (!getSymDefReader()->readSections(*CurInput, IsPostLto))
      return false;
    if (!getSymDefReader()->readSymbols(*CurInput, IsPostLto)) {
      ThisConfig.raise(Diag::file_has_error) << Input->decoratedPath();
      return false;
    }
    if (layoutInfo)
      layoutInfo->recordInputActions(LayoutInfo::Load, Input);
  } else if (CurInput->getKind() == InputFile::ELFDynObjFileKind) {
    eld::RegisterTimer T("Read ELF Shared Object Files", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    addInputFileToTar(CurInput, eld::MappingFile::SharedLibrary);
    CurInput->setToSkip();
    if (ThisConfig.isLinkPartial()) {
      ThisConfig.raise(Diag::err_shared_objects_in_partial_link)
          << Input->decoratedPath();
      return false;
    }
    if (Input->getAttribute().isStatic()) {
      ThisConfig.raise(Diag::err_mixed_shared_static_objects)
          << Input->decoratedPath();
      return false;
    }
    if (!isBackendInitialized()) {
      // Infer machine for selecting backend
      eld::Expected<uint16_t> Machine =
          getNewDynObjReader()->getMachine(*CurInput);
      if (!Machine) {
        ThisConfig.raiseDiagEntry(std::move(Machine.error()));
        return false;
      }
      llvm::cast<ObjectFile>(CurInput)->setMachine(*Machine);
      if (!initializeTarget(CurInput))
        return false;
    }
    auto ExpRead = getNewDynObjReader()->parseFile(*CurInput);
    // Currently, we have to consider two cases:
    // expRead returns an error: In this case, we report the error and return.
    // expRead returns false: Reading failed but we do not have error info
    // available. In this case, we just return false.
    if (!ExpRead.has_value() || !ExpRead.value()) {
      if (!ExpRead.has_value())
        ThisConfig.raiseDiagEntry(std::move(ExpRead.error()));
      return false;
    }
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
    ELFDynObjectFile *DynObjFile = llvm::cast<ELFDynObjectFile>(CurInput);
    if (DynObjFile->hasSymbolVersioningInfo())
      getTargetBackend().setShouldEmitVersioningSections(true);
#endif
    ThisModule->getDynLibraryList().push_back(CurInput);
  } else if (CurInput->getKind() == InputFile::GNUArchiveFileKind) {
    eld::RegisterTimer T("Read Archive Files",
                         "Archive Processing (supplemental)",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    std::string NameSpecPath;
    if (Input->getInputType() == Input::Namespec)
      NameSpecPath = "-l" + Input->getFileName();
    ArchiveFile *CurArchive = llvm::dyn_cast<eld::ArchiveFile>(CurInput);
    if (ThisConfig.getOptions().isInExcludeLIBS(Path, NameSpecPath))
      CurArchive->setNoExport();
    MemoryArea *MemArea = CurInput->getInput()->getMemArea();
    if (const ArchiveFile *AF = getArchiveFileFromMemoryAreaToAFMap(MemArea)) {
      ThisConfig.raise(Diag::verbose_reusing_archive_file_info)
          << Input->decoratedPath() << "\n";
      CurArchive->setArchiveFileInfo(AF->getArchiveFileInfo());
    }
    if (!CurArchive->hasVisitedInput()) {
      CurArchive->setVisitedInput(true);
      PluginManager &PM = ThisModule->getPluginManager();
      if (!PM.callVisitInputHook(*CurInput))
        return false;
    }
    uint32_t NumObjects = 0;
    eld::Expected<uint32_t> ExpNumObjects =
        getArchiveParser()->parseFile(*CurInput);
    if (!ExpNumObjects) {
      ThisConfig.raise(Diag::error_read_archive) << Input->decoratedPath();
      ThisConfig.raiseDiagEntry(std::move(ExpNumObjects.error()));
      return false;
    }
    NumObjects = ExpNumObjects.value();
    if ((NumObjects == 0) && IsPostLto) {
      llvm::StringRef FileType = " (ELF)";
      if (CurArchive->isMixedArchive())
        FileType = " (Mixed)";
      else if (CurArchive->isBitcodeArchive())
        FileType = " (Bitcode)";
      else if (CurArchive->isELFArchive())
        FileType = " (ELF)";
      if (layoutInfo) {
        layoutInfo->recordInputActions(LayoutInfo::SkippedRescan, Input,
                                       FileType.str());
      }
    }
    ThisModule->getArchiveLibraryList().push_back(CurInput);
    addInputFileToTar(CurInput, MappingFile::Kind::Archive);
    addToMemoryAreaToAFMap(*CurArchive);
  }
  // try to parse input as a linker script
  else if (CurInput->getKind() == InputFile::GNULinkerScriptKind) {
    // Inputs in an unrecognized format end up here. Diagnose tar archives
    // instead of lexing their binary contents as a linker script.
    if (InputTarReader::isTarArchive(CurInput->getContents())) {
      ThisConfig.raise(Diag::error_tar_archive_input) << Input->decoratedPath();
      ThisModule->setFailure(true);
      return false;
    }
    eld::RegisterTimer T("Read Linker Script", "Read all Input files",
                         ThisConfig.getOptions().printTimingStats());
    if (layoutInfo)
      layoutInfo->recordInputKind(CurInput->getKind());
    addInputFileToTar(CurInput, eld::MappingFile::LinkerScript);
    CurInput->setToSkip();
    if (!readAndActivateLinkerScript(CurInput,
                                     ScriptFile::ScriptActivationKind::Full)) {
      ThisModule->setFailure(true);
      return false;
    }
    LinkerScriptFile *LSFile = llvm::dyn_cast<eld::LinkerScriptFile>(CurInput);
    if (!LSFile->isAssignmentsProcessed())
      LSFile->processAssignments();
  }
  if (!ThisConfig.getDiagEngine()->diagnose()) {
    if (ThisModule->getPrinter()->isVerbose())
      ThisConfig.raise(Diag::function_has_error) << __PRETTY_FUNCTION__;
    return false;
  }
  return true;
}

bool ObjectLinker::overrideELFObjectWithBitCode(InputFile *CurInputFile) {
  // If neither -flto nor list-driven selection nor --fat-lto-objects is used,
  // then just move on.
  if (!ThisConfig.getOptions().hasLTO() && !LTOPatternList.size() &&
      !ThisConfig.getOptions().hasFatLTOObjects())
    return false;

  eld::RegisterTimer T("Read Mixed ELF/Bitcode Object Files",
                       "Mixed ELF/Bitcode Processing (supplemental)",
                       ThisConfig.getOptions().printTimingStats());

  ELFObjectFile *EObj = llvm::dyn_cast<eld::ELFObjectFile>(CurInputFile);
  if (!EObj)
    return false;

  Input *CurInput = CurInputFile->getInput();

  std::string Path = CurInput->decoratedPath();

  ELFSection *LLVMBCSection = EObj->getLLVMBCSection();
  if (!LLVMBCSection || !LLVMBCSection->getSize())
    return false;

  // Fat-LTO payloads are selected only when --fat-lto-objects is enabled.
  if (ELFSection::isFatLTOSection(LLVMBCSection->getName()) &&
      !ThisConfig.getOptions().hasFatLTOObjects())
    return false;

  bool MatchedPattern = false;
  if (LTOPatternList.size()) {
    uint64_t Hash = llvm::hash_combine(Path);
    // Check exclude list
    for (auto &I : LTOPatternList) {
      if (I->hasHash() && I->getHashValue() == Hash) {
        MatchedPattern = true;
        break;
      }
      // Resolved Path Match.
      if (I->matched(Path) ||
          I->matched(CurInput->getResolvedPath().getFullPath())) {
        MatchedPattern = true;
        break;
      }
    }
  }

  // if -flto is used use --exclude-lto-filelist
  // if -flto is not used, use --include-lto-filelist
  if (ThisConfig.getOptions().hasLTO()) {
    if (MatchedPattern)
      return false;
  } else if (LTOPatternList.size()) {
    // The file needs to be included, if
    // -flto option is not used and there is a match.
    if (!MatchedPattern)
      return false;
  } else if (!(ThisConfig.getOptions().hasFatLTOObjects() &&
               ELFSection::isFatLTOSection(LLVMBCSection->getName()))) {
    // We have to delay this to make sure llvmbc sections are handled using
    // exclude-lto-filelist and include-lto-filelist accordingly.
    return false;
  }

  if (ThisModule->getPrinter()->isVerbose())
    ThisConfig.raise(Diag::use_embedded_bitcode) << Path;

  if (ELFSection::isFatLTOSection(LLVMBCSection->getName())) {
    if (LayoutInfo *layoutInfo = ThisModule->getLayoutInfo())
      layoutInfo->annotateInputAction(CurInput, "Fat LTO object selected");
  }

  // LTO is needed. Since Bitcode was chosen.
  ThisModule->setLTONeeded();

  llvm::StringRef LLVMBCContents = CurInputFile->getSlice(
      LLVMBCSection->getOffset(), LLVMBCSection->getSize());

  InputFile *OverrideBCFile = InputFile::createEmbedded(
      CurInput, LLVMBCContents, ThisConfig.getDiagEngine());

  if (!OverrideBCFile ||
      OverrideBCFile->getKind() != InputFile::BitcodeFileKind) {
    ThisConfig.raise(Diag::error_invalid_embedded_bitcode)
        << Path << LLVMBCSection->getName();
    return false;
  }

  CurInput->setInputFile(OverrideBCFile);

  return true;
}

bool ObjectLinker::parseIncludeOrExcludeLTOfiles() {
  std::set<std::string> ListFiles;
  // if -flto is used use --exclude-lto-filelist
  // if -flto is not used, use --include-lto-filelist
  if (ThisConfig.getOptions().hasLTO())
    ListFiles = ThisConfig.getOptions().getExcludeLTOFiles();
  else
    ListFiles = ThisConfig.getOptions().getIncludeLTOFiles();

  for (const std::string &Name : ListFiles) {
    std::unique_ptr<MemoryArea> List(new MemoryArea(Name));
    if (!List->Init(ThisConfig.getDiagEngine()))
      return false;
    llvm::StringRef Buffer = List->getContents();
    while (!Buffer.empty()) {
      std::pair<StringRef, StringRef> LineAndRest = Buffer.split('\n');
      StringRef Line = LineAndRest.first.trim();
      // Comment lines starts with #
      if (!Line.empty() || !Line.starts_with("#"))
        LTOPatternList.emplace_back(
            make<WildcardPattern>(ThisModule->saveString(Line)));
      Buffer = LineAndRest.second;
    }
  }
  return true;
}

bool ObjectLinker::provideGlobalSymbolAndContents(std::string Name, size_t Sz,
                                                  uint32_t Alignment) {
  LDSymbol *Sym = ThisModule->getNamePool().findSymbol(Name);

  if (!Sym || !Sym->getResolveInfo() || !Sym->getResolveInfo()->isUndef())
    return true;

  char *Buf = ThisModule->getUninitBuffer(Sz);
  ELFSection *InputSect = ThisModule->createInternalSection(
      Module::InternalInputType::GlobalDataSymbols, LinkerSectionKind::Regular,
      ".rodata.internal." + Name, llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC,
      Alignment, 0);
  Fragment *F = make<RegionFragment>(llvm::StringRef(Buf, Sz), InputSect,
                                     Fragment::Type::Region, Alignment);
  InputSect->addFragmentAndUpdateSize(F);
  ELFObjectFile *EObj =
      llvm::dyn_cast<eld::ELFObjectFile>(InputSect->getInputFile());
  if (!EObj)
    return false;
  LayoutInfo *layoutInfo = ThisModule->getLayoutInfo();
  if (layoutInfo)
    layoutInfo->recordFragment(EObj, InputSect, F);
  LDSymbol *ProvideSym = ThisModule->getIRBuilder()->addSymbol(
      *EObj, Name, (ResolveInfo::Type)Sym->getResolveInfo()->getType(),
      ResolveInfo::Define, ResolveInfo::Global, Sz, 0, InputSect,
      Sym->getResolveInfo()->getVisibility(), true, EObj->getSections().size(),
      EObj->getSymbols().size());
  EObj->addSymbol(ProvideSym);
  return true;
}

bool ObjectLinker::setCommonSectionsFallbackToBSS() {
  ObjectFile *CommonInput =
      llvm::dyn_cast<ObjectFile>(ThisModule->getCommonInternalInput());
  auto Iter = std::find_if(CommonInput->getSections().begin(),
                           CommonInput->getSections().end(), [](Section *S) {
                             return llvm::isa<CommonELFSection>(S) &&
                                    !S->getOutputSection();
                           });
  // Do not proceed if there are no unassigned common sections.
  if (Iter == CommonInput->getSections().end())
    return true;
  SectionMap &SectionMap = ThisModule->getScript().getSectionMap();
  OutputSectionEntry *OutSecEntry = SectionMap.findOutputSectionEntry(".bss");
  ELFSection *OutSection = nullptr;
  RuleContainer *Rule = nullptr;

  if (OutSecEntry)
    OutSection = OutSecEntry->getSection();
  else {
    OutSection =
        ThisModule->createOutputSection(".bss", LinkerSectionKind::Regular,
                                        /*pType=*/0, /*pFlag=*/0,
                                        /*pAlign=*/0);
    OutSecEntry = OutSection->getOutputSection();
  }

  Rule = OutSecEntry->getLastRule();
  if (!Rule)
    Rule = OutSecEntry->createDefaultRule(*ThisModule);

  for (auto *S : CommonInput->getSections()) {
    if (!llvm::isa<CommonELFSection>(S) || S->getOutputSection())
      continue;
    S->setOutputSection(OutSecEntry);
    S->setMatchedLinkerScriptRule(Rule);
  }
  return true;
}

bool ObjectLinker::setCopyRelocSectionsFallbackToBSS() {
  ObjectFile *CopyRelocInput =
      llvm::dyn_cast<ObjectFile>(ThisModule->getInternalInput(
          Module::InternalInputType::CopyRelocSymbols));

  SectionMap &SectionMap = ThisModule->getScript().getSectionMap();
  OutputSectionEntry *OutSecEntry = SectionMap.findOutputSectionEntry(".bss");
  ELFSection *OutSection = nullptr;
  RuleContainer *Rule = nullptr;

  if (OutSecEntry)
    OutSection = OutSecEntry->getSection();
  else {
    OutSection =
        ThisModule->createOutputSection(".bss", LinkerSectionKind::Regular,
                                        /*pType=*/0, /*pFlag=*/0,
                                        /*pAlign=*/0);
    OutSecEntry = OutSection->getOutputSection();
  }

  Rule = OutSecEntry->getLastRule();
  if (!Rule)
    Rule = OutSecEntry->createDefaultRule(*ThisModule);

  for (auto *S : CopyRelocInput->getSections()) {
    if (S->getOutputSection())
      continue;
    S->setOutputSection(OutSecEntry);
    S->setMatchedLinkerScriptRule(Rule);
  }
  return true;
}

void ObjectLinker::accountSymForSymStats(SymbolStats &SymbolStats,
                                         const ResolveInfo &RI) {
  SymbolStats.Local += RI.isLocal();
  // NOTE: We are not counting absolute symbols here.
  SymbolStats.Global += RI.isGlobal();
  SymbolStats.Weak += RI.isWeak();
  SymbolStats.Hidden += RI.isHidden();
  // NOTE: We have to explicitly add isFile() here because
  // we set absolute property to false for STT_File symbols.
  SymbolStats.Absolute += RI.isAbsolute() || RI.isFile();
  SymbolStats.ProtectedSyms += RI.isProtected();
  SymbolStats.File += RI.isFile();
}

void ObjectLinker::accountSymForTotalSymStats(const ResolveInfo &RI) {
  accountSymForSymStats(TotalSymbolStats, RI);
}

void ObjectLinker::accountSymForDiscardedSymStats(const ResolveInfo &RI) {
  accountSymForSymStats(DiscardedSymbolStats, RI);
}

const ObjectLinker::SymbolStats &ObjectLinker::getTotalSymbolStats() const {
  return TotalSymbolStats;
}

const ObjectLinker::SymbolStats &ObjectLinker::getDiscardedSymbolStats() const {
  return DiscardedSymbolStats;
}

void ObjectLinker::reportPendingPluginRuleInsertions() const {
  const LinkerScript &Script = ThisModule->getLinkerScript();
  const auto &PendingRuleInsertions = Script.getPendingRuleInsertions();
  for (const auto &Item : PendingRuleInsertions) {
    const plugin::LinkerWrapper *LW = Item.first;
    for (const RuleContainer *R : Item.second) {
      std::string RuleString;
      llvm::raw_string_ostream Ss(RuleString);
      R->getInputDesc()->dumpSpec(Ss);
      ThisConfig.raise(Diag::warn_pending_rule_insertion)
          << Ss.str() << LW->getPlugin()->getPluginName()
          << R->getInputDesc()->getOutputDesc().getName();
    }
  }
}

void ObjectLinker::reportPendingScriptSectionInsertions() const {
  const LinkerScript &Script = ThisModule->getLinkerScript();
  const auto &PendingInsertions = Script.getPendingOutputSectionInsertions();
  for (const auto &Insertion : PendingInsertions) {
    if (Insertion.Context) {
      ThisConfig.raise(Diag::error_insert_output_section)
          << Insertion.SectionName
          << (Insertion.InsertAfter ? "AFTER" : "BEFORE")
          << Insertion.AnchorName << Insertion.Context;
    } else {
      std::string ContextString = "<unknown>";
      ThisConfig.raise(Diag::error_insert_output_section)
          << Insertion.SectionName
          << (Insertion.InsertAfter ? "AFTER" : "BEFORE")
          << Insertion.AnchorName << ContextString;
    }
  }
}

void ObjectLinker::finalizeOutputSectionFlags(OutputSectionEntry *OSE) const {
  ELFSection *S = OSE->getSection();
  uint32_t OutFlags = S->getFlags();
  auto OutSectType = OSE->getProlog().getType();

  if (OutSectType == OutputSectDesc::Type::DSECT ||
      OutSectType == OutputSectDesc::Type::COPY ||
      OutSectType == OutputSectDesc::Type::INFO ||
      OutSectType == OutputSectDesc::Type::OVERLAY) {
    OutFlags = S->getFlags();
    S->setFlags(OutFlags & ~llvm::ELF::SHF_ALLOC);
  }
}

void ObjectLinker::collectEntrySections() const {
  const std::vector<InputFile *> &InputFiles = ThisModule->getObjectList();
  SectionMap &SM = ThisModule->getLinkerScript().getSectionMap();
  std::vector<std::vector<ELFSection *>> InputToEntrySections(
      InputFiles.size());

  llvm::parallelFor(0, InputFiles.size(), [&](std::size_t I) {
    if (isPostLTOPhase() && InputFiles[I]->isBitcode())
      return;
    const ObjectFile *ObjFile = llvm::cast<ObjectFile>(InputFiles[I]);

    for (Section *S : ObjFile->getSections()) {
      ELFSection *ELFSect = llvm::dyn_cast<ELFSection>(S);
      if (!ELFSect)
        continue;
      RuleContainer *R = ELFSect->getMatchedLinkerScriptRule();

      if (R && R->isEntry()) {
        InputToEntrySections[I].push_back(ELFSect);
        continue;
      }

      for (auto *Entry : ThisConfig.getTargetOptions().getEntrySections()) {
        if (SM.matched(*Entry, ELFSect->getName(), ELFSect->getSectionHash())) {
          InputToEntrySections[I].push_back(ELFSect);
          break;
        }
      }
    }
  });

  for (const auto &EntrySections : InputToEntrySections) {
    for (ELFSection *ELFSect : EntrySections) {
      ThisConfig.raise(Diag::keeping_section)
          << ELFSect->getName()
          << ELFSect->getOriginalInput()->getInput()->decoratedPath();
      SM.addEntrySection(*ELFSect);
    }
  }
}

ArchiveParser *ObjectLinker::createArchiveParser() {
  return make<eld::ArchiveParser>(ThisConfig, *ThisModule);
}

ELFExecObjParser *ObjectLinker::createELFExecObjParser() {
  return make<eld::ELFExecObjParser>(ThisConfig, *ThisModule);
}

BitcodeReader *ObjectLinker::createBitcodeReader() {
  return make<eld::BitcodeReader>(ThisConfig, *ThisModule);
}

SymDefReader *ObjectLinker::createSymDefReader() {
  return make<eld::SymDefReader>(ThisConfig, *ThisModule);
}

ELFDynObjParser *ObjectLinker::createDynObjReader() {
  return make<eld::ELFDynObjParser>(ThisConfig, *ThisModule);
}

ELFRelocObjParser *ObjectLinker::createRelocObjParser() {
  return make<eld::ELFRelocObjParser>(ThisConfig, *ThisModule);
}

BinaryFileParser *ObjectLinker::createBinaryFileParser() {
  return make<eld::BinaryFileParser>(*ThisModule);
}

ELFObjectWriter *ObjectLinker::createWriter() {
  return make<eld::ELFObjectWriter>(ThisConfig, *ThisModule);
}

bool ObjectLinker::initializeTarget(InputFile *I) {
  ObjectFile *Obj = llvm::dyn_cast<ObjectFile>(I);
  if (!Obj)
    return {};
  uint16_t machine = Obj->getMachine();
  uint64_t is64bit = Obj->is64bit();
  if (!ThisModule->getLinker()->initializeTarget(machine, is64bit))
    return false;
  return true;
}

void ObjectLinker::sortAllInputSections(
    std::function<bool(const Section *, const Section *)> Cmp) {
  std::stable_sort(AllInputSections.begin(), AllInputSections.end(), Cmp);
}
