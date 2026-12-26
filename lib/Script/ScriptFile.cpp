//===- ScriptFile.cpp------------------------------------------------------===//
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

#include "eld/Script/ScriptFile.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ELDDirectory.h"
#include "eld/Input/InputTree.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Input/SearchDirs.h"
#include "eld/Script/EnterScopeCmd.h"
#include "eld/Script/EntryCmd.h"
#include "eld/Script/ExcludeFiles.h"
#include "eld/Script/ExitScopeCmd.h"
#include "eld/Script/Expression.h"
#include "eld/Script/ExternCmd.h"
#include "eld/Script/FileToken.h"
#include "eld/Script/GroupCmd.h"
#include "eld/Script/IncludeCmd.h"
#include "eld/Script/InputCmd.h"
#include "eld/Script/InputSectDesc.h"
#include "eld/Script/MemoryCmd.h"
#include "eld/Script/NoCrossRefsCmd.h"
#include "eld/Script/OutputArchCmd.h"
#include "eld/Script/OutputCmd.h"
#include "eld/Script/OutputFormatCmd.h"
#include "eld/Script/OutputSectDesc.h"
#include "eld/Script/OverlayDesc.h"
#include "eld/Script/PhdrsCmd.h"
#include "eld/Script/PluginCmd.h"
#include "eld/Script/ScriptCommand.h"
#include "eld/Script/ScriptSymbol.h"
#include "eld/Script/SearchDirCmd.h"
#include "eld/Script/SectionsCmd.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/StringList.h"
#include "eld/Script/VersionScript.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/MappingFile.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/ManagedStatic.h"
#include <string>

using namespace eld;

static eld::StringList *OldEpilogPhdrs = nullptr;
static bool HasEpilogPhdrs = false;
bool ScriptFile::IsFirstLinkerScriptWithSectionCommand = false;

//===----------------------------------------------------------------------===//
// ScriptFile
//===----------------------------------------------------------------------===//
ScriptFile::ScriptFile(Kind Kind, LinkerConfig &Config, Module &CurModule,
                       LinkerScriptFile &Input, InputBuilder &Builder)
    : ScriptFileKind(Kind), LinkConfig(Config), LinkModule(CurModule),
      ThisLinkerScriptFile(Input),
      Name(Input.getInput()->getResolvedPath().getNativePath()) {
  setContext(&Input);
}

ScriptFile::~ScriptFile() {}

void ScriptFile::setCommandContext(ScriptCommand *Cmd) {
  Cmd->setInputFileInContext(getContext());
  Cmd->setParent(getParent());
}

void ScriptFile::dump(llvm::raw_ostream &Outs) const {
  for (const auto &Elem : *this)
    (Elem)->dump(Outs);
}

bool ScriptFile::shouldEarlyActivate(const ScriptCommand *Cmd) {
  switch (Cmd->getKind()) {
  case ScriptCommand::ENTRY:
  case ScriptCommand::EXTERN:
  case ScriptCommand::OUTPUT:
  case ScriptCommand::PHDRS:
  case ScriptCommand::SEARCH_DIR:
    return true;
  case ScriptCommand::PLUGIN:
    return llvm::cast<PluginCmd>(Cmd)->getPluginType() ==
           plugin::Plugin::Type::LinkerPlugin;
  default:
    return false;
  }
}

eld::Expected<void> ScriptFile::earlyActivate(Module &CurModule,
                                              ScriptCommand *Cmd) {
  if (shouldEarlyActivate(Cmd))
    return Cmd->activateOnce(CurModule, LinkConfig);
  if (auto *SectionsCommand = llvm::dyn_cast<SectionsCmd>(Cmd)) {
    for (ScriptCommand *Child : SectionsCommand->getCommands()) {
      if (Child->isEntry()) {
        eld::Expected<void> E = Child->activateOnce(CurModule, LinkConfig);
        ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
      }
    }
  }
  return eld::Expected<void>();
}

eld::Expected<void> ScriptFile::activate(Module &CurModule) {
  return activate(CurModule, ScriptActivationKind::Full);
}

eld::Expected<void> ScriptFile::activate(Module &CurModule,
                                         ScriptActivationKind ActivationKind) {
  for (auto &SC : *this) {
    if (ActivationKind == ScriptActivationKind::Early) {
      eld::Expected<void> E = earlyActivate(CurModule, SC);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(E);
      continue;
    }
    // There can be multiple scripts included and the linker needs to be parse
    // each one of them.
    CurModule.getScript().addScriptCommand(SC);
    eld::Expected<void> E = SC->activateOnce(CurModule, LinkConfig);
    if (!E)
      return E;
  }
  if (ActivationKind == ScriptActivationKind::Early)
    return eld::Expected<void>();
  for (auto *O : OverlayDescs)
    CurModule.getScript().addOverlayDesc(O);

  // Resolve OVERLAY member names to OutputSectionEntry pointers so that layout
  // can discover overlay membership from the output-section entries.
  for (auto *O : OverlayDescs) {
    // Overlay expressions are evaluated during layout; retain the script path
    // for diagnostics produced at that point.
    if (O->hasStart())
      O->getStart()->setContext(getPath().str());
    if (O->hasLMA())
      O->getLMA()->setContext(getPath().str());
    for (const StrToken *NameTok : O->getPendingMemberNames()) {
      if (!NameTok)
        continue;
      OutputSectionEntry *OSE =
          CurModule.getScript().getSectionMap().findOutputSectionEntry(
              NameTok->getName());
      if (!OSE)
        continue;
      if (OSE->hasOverlayDesc() && OSE->getOverlayDesc() != O)
        continue;
      OSE->setOverlayDesc(O);
      O->addMember(OSE);
    }
  }

  if (ScriptFileKind == Kind::DynamicList && DynamicListSymbols) {
    for (ScriptSymbol *Sym : *DynamicListSymbols)
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Sym->activate());
  }

  // A -T script may embed its own VERSION{} block. Record it now so
  // parseVersionScript() can register its nodes later, once the target
  // backend is guaranteed to be initialized, which is not yet the case here.
  if (getVersionScript())
    CurModule.addLinkerScriptVersionScript(getVersionScript());

  return eld::Expected<void>();
}

ScriptCommand *ScriptFile::addEntryPoint(const std::string &Symbol) {
  auto *Entry = make<EntryCmd>(Symbol);
  setCommandContext(Entry);

  if (ScriptStateInSectionsCommmand) {
    LinkerScriptSectionsCommand->pushBack(Entry);
  } else {
    LinkerScriptCommandQueue.push_back(Entry);
  }
  return Entry;
}

ExternCmd *ScriptFile::addExtern(StringList &List) {
  auto *ExternCmd = make<eld::ExternCmd>(List);
  setCommandContext(ExternCmd);
  LinkerScriptCommandQueue.push_back(ExternCmd);
  return ExternCmd;
}

void ScriptFile::addNoCrossRefs(StringList &List) {
  auto *NoCrossRefs =
      make<NoCrossRefsCmd>(List, LinkerScriptCommandQueue.size());
  setCommandContext(NoCrossRefs);
  LinkerScriptCommandQueue.push_back(NoCrossRefs);
}

void ScriptFile::addInputToTar(const std::string &Filename,
                               const std::string &ResolvedPath) const {
  if (!LinkModule.getOutputTarWriter())
    return;
  LinkModule.getOutputTarWriter()->createAndAddScriptFile(Filename,
                                                          ResolvedPath);
}

bool ScriptFile::searchIncludeFile(llvm::StringRef Name,
                                   llvm::StringRef FileName,
                                   bool UseChroot) const {
  bool Found = UseChroot ? LinkConfig.existsInChroot(FileName)
                         : llvm::sys::fs::exists(FileName);
  LinkConfig.raise(Diag::verbose_trying_script_include_file)
      << FileName << Name << (Found ? "found" : "not found");
  return Found;
}

InputToken *ScriptFile::findResolvedFilename(InputToken *Input) {
  // Namespecs are resolved later by Input::resolvePath.
  if (!LinkConfig.getOptions().hasMappingFile() ||
      llvm::isa<eld::NameSpec>(Input))
    return Input;

  std::string ResolvedFilename = LinkConfig.getHashFromFile(Input->getName());
  if (llvm::sys::fs::exists(ResolvedFilename))
    return createFileToken(ResolvedFilename, Input->getAsNeeded());
  return Input;
}

std::string ScriptFile::findIncludeFile(const std::string &Filename,
                                        bool &Result, bool State) {
  LinkerConfig &Config = LinkConfig;
  bool HasMapping = Config.getOptions().hasMappingFile();
  Result = true;

  // Add INCLUDE Command
  auto *IncludeCmd = eld::make<eld::IncludeCmd>(Filename, !State);
  setCommandContext(IncludeCmd);
  if (IsLeavingOutputSectDesc) {
    LinkerScriptSectionsCommand->pushBack(IncludeCmd);
    IncludeCmd->setParent(LinkerScriptSectionsCommand);
  } else if (getParent()) {
    IncludeCmd->setParent(getParent());
    getParent()->pushBack(IncludeCmd);
  } else
    LinkerScriptCommandQueue.push_back(IncludeCmd);

  // If there is a mapping file, find the hash from the mapping file and
  // return a proper status.
  if (HasMapping) {
    std::string ResolvedFilePath = LinkConfig.getHashFromFile(Filename);
    if (!llvm::sys::fs::exists(ResolvedFilePath)) {
      if (State) {
        LinkModule.setFailure(true);
        Config.raise(Diag::fatal_cannot_read_input) << Filename;
      }
      Result = false;
    }
    return ResolvedFilePath;
  }

  if (searchIncludeFile(Filename, Filename, /*UseChroot=*/true)) {
    std::string ResolvedFilePath = Config.applyChroot(Filename);
    addInputToTar(Filename, ResolvedFilePath);
    return ResolvedFilePath;
  }

  for (auto *Dir : Config.getSearchDirs().getDirectories()) {
    std::string Path = Dir->getName();
    Path += "/";
    Path += Filename;
    if (searchIncludeFile(Filename, Path, /*UseChroot=*/false)) {
      addInputToTar(Filename, Path);
      return Path;
    }
  }
  Result = false;
  if (!Result && State) {
    Config.raise(Diag::fatal_cannot_read_input) << Filename;
    LinkModule.setFailure(true);
    return Filename;
  }
  return Filename;
}

void ScriptFile::addOutputFormatCmd(const std::string &Name) {
  auto *Cmd = make<OutputFormatCmd>(Name);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addOutputFormatCmd(const std::string &DefaultFormat,
                                    const std::string &BigEndianFormat,
                                    const std::string &LittleEndianFormat) {
  auto *Cmd =
      make<OutputFormatCmd>(DefaultFormat, BigEndianFormat, LittleEndianFormat);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addGroupCmd(StringList &Strings, const Attribute &Attributes) {
  auto *Cmd = make<GroupCmd>(LinkConfig, Strings, Attributes, *this);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addInputCmd(StringList &Strings, const Attribute &Attributes) {
  auto *Cmd = make<InputCmd>(LinkConfig, Strings, Attributes, *this);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addOutputCmd(const std::string &FileName) {
  auto *Cmd = make<OutputCmd>(FileName);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addSearchDirCmd(const std::string &Path) {
  auto *Cmd = make<SearchDirCmd>(Path);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

void ScriptFile::addOutputArchCmd(const std::string &Arch) {
  auto *Cmd = make<OutputArchCmd>(Arch);
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
}

Assignment *ScriptFile::addAssignment(const std::string &SymbolName,
                                      Expression *ScriptExpression,
                                      Assignment::Type AssignmentType) {
  Assignment *NewAssignment = nullptr;
  if (ScriptStateInSectionsCommmand) {
    assert(!LinkerScriptCommandQueue.empty());
    SectionsCmd *Sections = LinkerScriptSectionsCommand;
    if (ScriptStateInsideOutputSection) {
      assert(!Sections->empty());
      NewAssignment =
          make<Assignment>(Assignment::AfterInputSectDesc, AssignmentType,
                           SymbolName, ScriptExpression);
      setCommandContext(NewAssignment);
      OutputSectionDescription->pushBack(NewAssignment);
    } else {
      NewAssignment =
          make<Assignment>(Assignment::AfterOutputSection, AssignmentType,
                           SymbolName, ScriptExpression);
      setCommandContext(NewAssignment);
      Sections->pushBack(NewAssignment);
    }
  } else {
    Assignment::Level Lvl = Assignment::Level::Unknown;
    NewAssignment =
        make<Assignment>(Lvl, AssignmentType, SymbolName, ScriptExpression);
    setCommandContext(NewAssignment);
    LinkerScriptCommandQueue.push_back(NewAssignment);
  }
  Assignments.push_back(NewAssignment);
  return NewAssignment;
}

bool ScriptFile::hasSectionsCommand() const {
  return LinkerScriptHasSectionsCommand;
}

void ScriptFile::enterSectionsCmd() {
  LinkerScriptHasSectionsCommand = true;
  // Also mark global script state so other scripts parsed later
  // can correctly set the level of assignments.
  LinkModule.getScript().setHasSectionsCmd();
  ScriptStateInSectionsCommmand = true;
  auto *Cmd = make<SectionsCmd>();
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
  LinkerScriptSectionsCommand = Cmd;
  push(LinkerScriptSectionsCommand);
  LinkerScriptSectionsCommand->pushBack(enterScope());
}

ScriptCommand *ScriptFile::enterScope() {
  auto *Cmd = make<EnterScopeCmd>();
  setCommandContext(Cmd);
  return Cmd;
}

ScriptCommand *ScriptFile::exitScope() {
  auto *Cmd = make<ExitScopeCmd>();
  setCommandContext(Cmd);
  pop();
  return Cmd;
}

void ScriptFile::leavingOutputSectDesc() { IsLeavingOutputSectDesc = true; }

void ScriptFile::leaveSectionsCmd() {
  LinkerScriptSectionsCommand->pushBack(exitScope());
  ScriptStateInSectionsCommmand = false;
}

void ScriptFile::enterOutputSectDesc(const std::string &Name,
                                     const OutputSectDesc::Prolog &Prolog) {
  assert(!LinkerScriptCommandQueue.empty());
  assert(ScriptStateInSectionsCommmand);
  ASSERT(OutputSectionDescription == nullptr, "OutputSectDesc should be null");
  OutputSectionDescription = make<OutputSectDesc>(Name);
  setCommandContext(OutputSectionDescription);
  OutputSectionDescription->setProlog(Prolog);
  LinkerScriptSectionsCommand->pushBack(OutputSectionDescription);
  ScriptStateInsideOutputSection = true;
  IsFirstLinkerScriptWithSectionCommand = true;
  push(OutputSectionDescription);
  OutputSectionDescription->pushBack(enterScope());
  IsLeavingOutputSectDesc = false;
  LinkModule.addToOutputSectionDescNameSet(Name);
}

void ScriptFile::leaveOutputSectDesc(const OutputSectDesc::Epilog &Epilog) {
  if (ScriptFileStack.empty())
    return;
  assert(!LinkerScriptCommandQueue.empty() && ScriptStateInSectionsCommmand);
  bool OuthasPhdrs = Epilog.hasPhdrs();
  HasEpilogPhdrs |= OuthasPhdrs;

  assert(!LinkerScriptSectionsCommand->empty() &&
         ScriptStateInsideOutputSection);
  auto E = OutputSectionDescription->setEpilog(Epilog);
  if (!E)
    LinkConfig.raiseDiagEntry(std::move(E.error()));

  IsLeavingOutputSectDesc = true;

  // Add a default spec to catch rules that belong to the output section.
  InputSectDesc::Spec DefaultSpec;
  StringList *StringList = createStringList();
  DefaultSpec.WildcardFilePattern =
      createAndRegisterWildcardPattern(createParserStr("*", 1));
  StringList->pushBack(createAndRegisterWildcardPattern(
      eld::make<StrToken>(OutputSectionDescription->getName())));
  DefaultSpec.WildcardSectionPattern = StringList;
  DefaultSpec.InputArchiveMember = nullptr;
  DefaultSpec.InputIsArchive = 0;
  InputSectDesc *Spec = make<InputSectDesc>(
      LinkModule.getScript().getIncrementedRuleCount(),
      InputSectDesc::SpecialNoKeep, DefaultSpec, *OutputSectionDescription);
  Spec->setInputFileInContext(
      LinkModule.getInternalInput(Module::InternalInputType::Script));
  Spec->setParent(getParent());
  OutputSectionDescription->pushBack(Spec);

  OutputSectionDescription->pushBack(exitScope());

  ScriptStateInsideOutputSection = false;

  if (OuthasPhdrs)
    OldEpilogPhdrs = Epilog.getPhdrs();

  // If no PHDR specified and output has NOLOAD, we need to consider this
  // separately.
  if (OutputSectionDescription->getProlog().getType() ==
      OutputSectDesc::NOLOAD) {
    OutputSectionDescription = nullptr;
    return;
  }

  if (HasEpilogPhdrs && !OuthasPhdrs && OldEpilogPhdrs) {
    if (OldEpilogPhdrs->size() == 1)
      OutputSectionDescription->getEpilog().ScriptPhdrs = OldEpilogPhdrs;
    else if (OldEpilogPhdrs->size() > 1) {
      OutputSectionDescription->getEpilog().ScriptPhdrs = createStringList();
      OutputSectionDescription->getEpilog().ScriptPhdrs->pushBack(
          createStrToken(OldEpilogPhdrs->back()->getName()));
    } else
      LinkConfig.raise(Diag::err_cant_figure_which_phdr)
          << OutputSectionDescription->getName();
  }
  OutputSectionDescription = nullptr;
}

void ScriptFile::addInputSectDesc(InputSectDesc::Policy Policy,
                                  const InputSectDesc::Spec &Spec) {
  assert(!LinkerScriptCommandQueue.empty());
  assert(ScriptStateInSectionsCommmand);

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();

  assert(!LinkerScriptSectionsCommand->empty() &&
         ScriptStateInsideOutputSection);

  if (LayoutInfo)
    LayoutInfo->recordLinkerScriptRule();

  InputSectDesc *Desc = nullptr;

  if (!Spec.WildcardSectionPattern) {
    LinkConfig.raise(Diag::files_no_wildcard_rules)
        << Spec.getFilePattern().getName()
        << OutputSectionDescription->getName();
    InputSectDesc::Spec NoWildcardSectionsSpec = Spec;
    StringList *StringList = createStringList();
    // Add a rule to grab all the sections from the input file
    // This way no rule matching logic needs to be modified
    StringList->pushBack(
        createAndRegisterWildcardPattern(eld::make<StrToken>("*")));
    NoWildcardSectionsSpec.WildcardSectionPattern = StringList;
    Desc = make<InputSectDesc>(LinkModule.getScript().getIncrementedRuleCount(),
                               Policy, NoWildcardSectionsSpec,
                               *OutputSectionDescription);
  } else {
    Desc = make<InputSectDesc>(LinkModule.getScript().getIncrementedRuleCount(),
                               Policy, Spec, *OutputSectionDescription);
  }
  setCommandContext(Desc);
  OutputSectionDescription->pushBack(Desc);
}

StringList *ScriptFile::createStringList() {
  return (ScriptFileStringList = make<StringList>());
}

ExcludeFiles *ScriptFile::createExcludeFiles() {
  return (MPExcludeFiles = make<ExcludeFiles>(ExcludeFiles()));
}

void ScriptFile::setAsNeeded(bool Enable) { LinkerScriptHasAsNeeded = Enable; }

StrToken *ScriptFile::createStrToken(const std::string &String) {
  return make<StrToken>(String);
}

FileToken *ScriptFile::createFileToken(const std::string &String,
                                       bool AsNeeded) {
  return make<FileToken>(String, AsNeeded);
}

NameSpec *ScriptFile::createNameSpecToken(const std::string &String,
                                          bool AsNeeded) {
  return make<NameSpec>(String, AsNeeded);
}

WildcardPattern *ScriptFile::createAndRegisterWildcardPattern(
    StrToken *S, WildcardPattern::SortPolicy P, ExcludeFiles *E) {
  auto F = ScriptWildcardPatternMap.find(S->getName());
  if (F != ScriptWildcardPatternMap.end())
    return F->second;
  WildcardPattern *Pat = make<WildcardPattern>(S, P, E);
  LinkModule.getScript().registerWildCardPattern(Pat);
  return Pat;
}

WildcardPattern *ScriptFile::createAndRegisterWildcardPattern(
    llvm::StringRef S, WildcardPattern::SortPolicy P, ExcludeFiles *E) {
  StrToken *Tok = createParserStr(S.str());
  return createAndRegisterWildcardPattern(Tok, P, E);
}

ScriptSymbol *ScriptFile::createScriptSymbol(const StrToken *S) const {
  return make<ScriptSymbol>(S->getName());
}

ScriptSymbol *ScriptFile::createScriptSymbol(llvm::StringRef S) const {
  return make<ScriptSymbol>(S.str());
}

StrToken *ScriptFile::createParserStr(const char *RawText, size_t Length) {
  std::string Text = std::string(RawText, Length);
  // Remove double-quote characters.
  Text.erase(std::remove(Text.begin(), Text.end(), '"'), Text.end());
  return make<eld::StrToken>(Text);
}

StrToken *ScriptFile::createParserStr(llvm::StringRef S) {
  bool isLeftQuoted = false;
  bool isRightQuoted = false;
  if (S.starts_with("\"")) {
    S = S.substr(1);
    isLeftQuoted = true;
  }
  if (S.ends_with("\"")) {
    S = S.drop_back(1);
    isRightQuoted = true;
  }
  StrToken *Tok = make<eld::StrToken>(S.str());
  if (isLeftQuoted && isRightQuoted)
    Tok->setQuoted();
  if (isLeftQuoted)
    Tok->setLeftQuoted();
  if (isRightQuoted)
    Tok->setRightQuoted();
  return Tok;
}

void ScriptFile::enterPhdrsCmd() {
  ScriptStateInPHDRSCommand = true;
  LinkModule.getScript().setPhdrsSpecified();
  auto *Cmd = make<PhdrsCmd>();
  setCommandContext(Cmd);
  LinkerScriptCommandQueue.push_back(Cmd);
  LinkerScriptPHDRSCommand = Cmd;
  push(LinkerScriptPHDRSCommand);
  LinkerScriptPHDRSCommand->pushBack(enterScope());
}

void ScriptFile::leavePhdrsCmd() {
  ScriptStateInPHDRSCommand = false;
  LinkerScriptPHDRSCommand->pushBack(exitScope());
}

void ScriptFile::addPhdrDesc(const PhdrSpec &Spec) {
  assert(!LinkerScriptCommandQueue.empty());
  assert(ScriptStateInPHDRSCommand);
  auto *Cmd = make<PhdrDesc>(Spec);
  setCommandContext(Cmd);
  LinkerScriptPHDRSCommand->pushBack(Cmd);
}

PluginCmd *ScriptFile::addPlugin(plugin::Plugin::Type T, std::string Name,
                                 std::string R, std::string O) {
  auto *Plugin = make<PluginCmd>(T, Name, R, O);
  setCommandContext(Plugin);
  LinkerScriptCommandQueue.push_back(Plugin);
  return Plugin;
}

InputFile *ScriptFile::getContext() const {
  return ScriptFileStack.empty() ? nullptr : ScriptFileStack.top();
}

void ScriptFile::setContext(InputFile *File) {
  // FIXME: Ideally this should never be hit, maybe add an assert?
  if (getContext() == File)
    return;
  ScriptFileStack.push(File);
}

llvm::StringRef ScriptFile::getPath() const {
  return LinkModule.saveString(
      ThisLinkerScriptFile.getInput()->decoratedPath());
}

std::vector<ScriptSymbol *> *ScriptFile::createDynamicList() {
  if (DynamicListSymbols)
    return DynamicListSymbols;
  DynamicListSymbols = make<std::vector<ScriptSymbol *>>();
  return DynamicListSymbols;
}

void ScriptFile::addSymbolToDynamicList(ScriptSymbol *S) {
  if (LinkModule.getPrinter()->isVerbose())
    LinkConfig.raise(Diag::reading_dynamic_list)
        << getContext()->getInput()->decoratedPath() << S->getName();
  DynamicListSymbols->push_back(S);
}

void ScriptFile::addSymbolToExternList(StrToken *S) {
  if (LinkModule.getPrinter()->isVerbose())
    LinkConfig.raise(Diag::reading_extern_list)
        << getContext()->getInput()->decoratedPath() << S->getName();
  ScriptFileExternCommand->addExternCommand(S);
}

ExternCmd *ScriptFile::createExternCmd() {
  if (!ScriptFileExternCommand)
    ScriptFileExternCommand = addExtern(*createStringList());
  return ScriptFileExternCommand;
}

VersionScript *ScriptFile::createVersionScript() {
  if (!LinkerVersionScript)
    LinkerVersionScript = make<eld::VersionScript>(&ThisLinkerScriptFile);
  return LinkerVersionScript;
}

VersionScript *ScriptFile::getVersionScript() { return LinkerVersionScript; }

void ScriptFile::addMemoryRegion(StrToken *Name, StrToken *Attributes,
                                 Expression *Origin, Expression *Length) {
  if (!MemoryCmd) {
    MemoryCmd = eld::make<eld::MemoryCmd>();
    setCommandContext(MemoryCmd);
    LinkerScriptCommandQueue.push_back(MemoryCmd);
  }
  MemoryDesc *Desc =
      eld::make<MemoryDesc>(MemorySpec(Name, Attributes, Origin, Length));
  setCommandContext(Desc);
  MemoryCmd->pushBack(Desc);
}

void ScriptFile::addOutputSectData(OutputSectData::OSDKind DataKind,
                                   Expression *Expr) {
  assert(ScriptStateInSectionsCommmand);

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  if (LayoutInfo)
    LayoutInfo->recordLinkerScriptRule();

  ASSERT(Expr, "expr must not be null!");

  OutputSectData *OSD =
      OutputSectData::create(LinkModule.getScript().getIncrementedRuleCount(),
                             *OutputSectionDescription, DataKind, *Expr);
  setCommandContext(OSD);
  OutputSectionDescription->pushBack(OSD);
}

void ScriptFile::addLinkerVersionData() {
  assert(ScriptStateInSectionsCommmand);

  if (!LinkConfig.getOptions().isLinkerVersionDirectiveEnabled())
    return;

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  if (LayoutInfo)
    LayoutInfo->recordLinkerScriptRule();

  auto *OSD = LinkerVersionOutputData::create(
      LinkModule.getScript().getIncrementedRuleCount(),
      *OutputSectionDescription);
  setCommandContext(OSD);
  OutputSectionDescription->pushBack(OSD);
}

void ScriptFile::addASCIZ(std::string Str) {
  assert(ScriptStateInSectionsCommmand);

  LayoutInfo *LayoutInfo = LinkModule.getLayoutInfo();
  if (LayoutInfo)
    LayoutInfo->recordLinkerScriptRule();

  OutputSectData *OSD =
      OutputSectData::create(LinkModule.getScript().getIncrementedRuleCount(),
                             *OutputSectionDescription, Str);
  setCommandContext(OSD);
  OutputSectionDescription->pushBack(OSD);
}

void ScriptFile::addRegionAlias(const StrToken &Alias, const StrToken &Region) {
  auto *AliasCommand = eld::make<RegionAlias>(Alias, Region);
  setCommandContext(AliasCommand);
  LinkerScriptCommandQueue.push_back(AliasCommand);
}

void ScriptFile::processAssignments() {
  for (auto &Assign : getAssignments()) {
    Assign->processAssignment(LinkModule, ThisLinkerScriptFile);
  }
}

OverlayDesc *ScriptFile::createOverlayDesc(uint32_t ID, Expression *Start,
                                           bool HasStart, bool NoCrossRefs,
                                           Expression *LMA,
                                           const OutputSectDesc::Epilog &E) {
  auto *O = make<OverlayDesc>(ID, Start, HasStart, NoCrossRefs, LMA, E);
  OverlayDescs.push_back(O);
  return O;
}
