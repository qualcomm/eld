//===- YamlLayoutPrinter.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#include "eld/LayoutMap/YamlLayoutPrinter.h"
#include "eld/Config/Version.h"
#include "eld/Core/Module.h"
#include "eld/Input/ArchiveMemberInput.h"
#include "eld/Input/ObjectFile.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/StringRefUtils.h"
#include "eld/SymbolResolver/NamePool.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Compression.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Signals.h"
#include <string>

using namespace eld;
using namespace llvm;

YamlLayoutPrinter::YamlLayoutPrinter(LinkerConfig &Config,
                                     eld::LayoutInfo *Layout)
    : LinkConfig(Config), LayoutInfo(Layout) {}

eld::Expected<void> YamlLayoutPrinter::init() {
  GeneralOptions &Options = LinkConfig.getOptions();
  if (Options.getPrintMap())
    return {};
  if (!Options.getMapFile().empty()) {
    std::string LayoutFileName = Options.getMapFile();
    if (!Options.isDefaultMapStyleYAML())
      LayoutFileName += ".yaml";
    std::error_code Error;
    LayoutFile =
        new llvm::raw_fd_ostream(LayoutFileName, Error, llvm::sys::fs::OF_None);
    if (Error) {
      return std::make_unique<plugin::DiagnosticEntry>(
          plugin::FatalDiagnosticEntry(Diag::fatal_unwritable_output,
                                       {LayoutFileName, Error.message()}));
    }
    Defaults.push_back({"NoVerify", std::to_string(Options.getVerifyLink()),
                        "Enable Linker verification"});
    Defaults.push_back({"MaxGPSize", std::to_string(Options.getGPSize()),
                        "GP Size value for Small Data"});
    char const *Separator = "";
    for (const auto *Arg : Options.getArgs()) {
      CommandLine.append(Separator);
      Separator = " ";
      if (Arg)
        CommandLine.append(std::string(Arg));
    }
  }
  Options.setBuildCRef();
  return {};
}

llvm::raw_ostream &YamlLayoutPrinter::getOutputStream() const {
  if (LayoutFile) {
    LayoutFile->flush();
    return *LayoutFile;
  }
  return llvm::errs();
}

void YamlLayoutPrinter::insertCommons(std::vector<eld::LDYAML::Common> &Commons,
                                      const std::vector<ResolveInfo *> &Infos) {
  for (auto &I : Infos) {
    eld::LDYAML::Common Common;
    Common.Name = LayoutInfo->showSymbolName(
        StringRef(I->getNameData(), I->getNameSize()));
    Common.Size = I->getSize();
    InputFile *Input = I->getResolvedOrigin();
    if (Input != nullptr)
      Common.InputPath = LayoutInfo->getPath(Input->getInput());
    if (Input->getInput()->isArchiveMember())
      Common.InputName = Input->getInput()->getName();
    Commons.push_back(Common);
  }
}

void YamlLayoutPrinter::addInputs(
    std::vector<std::shared_ptr<eld::LDYAML::InputFile>> &Inputs,
    eld::Module &Module) {
  InputBuilder &InputBuilder = Module.getIRBuilder()->getInputBuilder();
  const std::vector<Node *> &InputVector = InputBuilder.getInputs();
  eld::LDYAML::RegularInput I;
  eld::LDYAML::Archive A;
  for (auto &Input : InputVector) {
    FileNode *Node = llvm::dyn_cast<FileNode>(Input);
    if (!Node)
      continue;
    eld::Input *Inp = Node->getInput();
    InputFile *InpFile = Inp->getInputFile();
    if (!InpFile)
      continue;
    if (InpFile->isArchive()) {
      A.Name = LayoutInfo->getPath(Inp);
      A.Used = InpFile->isUsed();
      for (auto &M :
           llvm::dyn_cast<eld::ArchiveFile>(InpFile)->getAllMembers()) {
        I.Name = llvm::dyn_cast<eld::ArchiveMemberInput>(M)->getName();
        I.Used = M->getInputFile()->isUsed();
        A.ArchiveMembers.push_back(
            std::make_shared<eld::LDYAML::RegularInput>(std::move(I)));
      }
      Inputs.push_back(std::make_shared<eld::LDYAML::Archive>(std::move(A)));
      continue;
    }
    I.Name = LayoutInfo->getPath(Inp);
    I.Used = InpFile->isUsed();
    Inputs.push_back(std::make_shared<eld::LDYAML::RegularInput>(std::move(I)));
  }
}

eld::LDYAML::LinkStats YamlLayoutPrinter::addStat(std::string S,
                                                  uint64_t Count) {
  eld::LDYAML::LinkStats L;
  L.Name = S;
  L.Count = Count;
  return L;
}

std::string YamlLayoutPrinter::getSetAddressByStr(const ResolveInfo *R) const {
  const LayoutInfo::SetSymbolAddressOpsMapT &SetSymbolAddressOps =
      LayoutInfo->getSetSymbolAddressOps();
  auto SetAddress = SetSymbolAddressOps.find(R);
  if (SetAddress == SetSymbolAddressOps.end())
    return "";
  return SetAddress->getSecond()->getPluginName();
}

void YamlLayoutPrinter::addStats(LayoutInfo::Stats &L,
                                 std::vector<eld::LDYAML::LinkStats> &S) {
  S.push_back(addStat("ObjectFiles", L.InputFiles.NumElfObjectFiles));
  S.push_back(addStat("LinkerScripts", L.InputFiles.NumLinkerScripts));
  S.push_back(addStat("SharedObjects", L.InputFiles.NumSharedObjectFiles));
  S.push_back(addStat("SymDefFiles", L.InputFiles.NumSymDefFiles));
  S.push_back(addStat("ThreadCount", L.NumThreads));
  S.push_back(addStat("ArchiveFiles", L.InputFiles.NumArchiveFiles));
  S.push_back(addStat("GroupTraversals", L.InputFiles.NumGroupTraversal));
  S.push_back(addStat("BitcodeFiles", L.InputFiles.NumBitCodeFiles));
  S.push_back(addStat("ZeroSizedSections", L.Sections.NumZeroSizedSection));
  S.push_back(
      addStat("SectionsGarbageCollected", L.NumSectionsGarbageCollected));
  S.push_back(addStat("ZeroSizedSectionsGarbageCollected",
                      L.NumZeroSizedSectionsGarbageCollected));
  S.push_back(addStat("NumLinkerScriptRules", L.NumLinkerScriptRules));
  S.push_back(addStat("NumOutputSections", L.NumOutputSections));
  S.push_back(addStat("NumPlugins", L.NumPlugins));
  S.push_back(addStat("NumOrphans", L.NumOrphans));
  S.push_back(addStat("NumTrampolines", L.NumTrampolines));
  S.push_back(addStat("NoRuleMatches", L.NumNoRuleMatch));
  S.push_back(addStat("LinkTime", L.LinkTime));
}

eld::LDYAML::Module
eld::YamlLayoutPrinter::buildYaml(eld::Module &Module,
                                  GNULDBackend const &Backend) {
  bool HasSectionsCmd = Module.getScript().getLinkerScriptHasSectionsCommand();
  eld::LDYAML::Module Result;
  Result.ModuleHeader.Architecture =
      LinkConfig.getTargetOptions().getTriple().getArchName().str();
  std::string FlagString =
      Backend.getInfo().flagString(Backend.getInfo().getELFFlags());
  if (!FlagString.empty())
    Result.ModuleHeader.Emulation = FlagString;

  Result.ModuleHeader.AddressSize =
      LinkConfig.getTargetOptions().is32Bits() ? "32bit" : "64bit";
  Result.ModuleHeader.ABIPageSize = Backend.getABIPageSize();
  for (auto const &I : Defaults) {
    Result.CommandLineDefaults.push_back({I.Name, I.Value, I.Desc.str()});
  }
  Result.ModuleVersion.VendorVersion = eld::getVendorVersion().str();
  Result.ModuleVersion.ELDVersion = eld::getELDVersion().str();

  for (auto &I : LayoutInfo->getArchiveRecordRange()) {
    std::pair<std::string, std::string> Ret = LayoutInfo->getArchiveRecord(I);
    Result.ArchiveRecords.push_back({Ret.first, Ret.second});
  }
  insertCommons(Result.Commons, LayoutInfo->getAllocatedCommonSymbols(Module));
  addStats(LayoutInfo->getLinkStats(), Result.Stats);
  Result.Features.assign(LayoutInfo->getFeatureRange().begin(),
                         LayoutInfo->getFeatureRange().end());
  addInputs(Result.InputFileInfo, Module);
  for (auto &I : LayoutInfo->getInputActionRange()) {
    std::string Action = LayoutInfo->getStringFromLoadSequence(I);
    Result.InputActions.push_back(Action);
  }
  for (auto &Script : LayoutInfo->getLinkerScriptRange()) {
    std::string Indent = "";
    for (uint32_t I = 0; I < Script.Depth; ++I)
      Indent += "\t";
    std::string LinkerScriptName = Script.Include;
    if (LinkConfig.getOptions().hasMappingFile())
      LinkerScriptName =
          LayoutInfo->getPath(LinkerScriptName) + "(" + LinkerScriptName + ")";
    if (!Script.Found)
      LinkerScriptName += "(NOTFOUND)";
    if (!Script.RemappedFrom.empty())
      LinkerScriptName += " # remapped from " + Script.RemappedFrom;
    Result.LinkerScriptsUsed.push_back(Indent + LinkerScriptName);
  }
  Result.BuildType = LinkConfig.isSharedLibraryOrPIE()
                         ? LinkerConfig::OutputKind::SharedLibrary
                         : LinkConfig.getOutputKind();
  Result.OutputFile = LinkConfig.getOptions().outputFileName();
  Result.CommandLine = CommandLine;
  Result.EntryAddress = getEntryAddress(Module, Backend);
  auto AddAssignment = [&](const Assignment *A) {
    eld::LDYAML::Assignment Assignment;
    Assignment.Name = A->getName();
    Assignment.Value = A->getValue();
    {
      raw_string_ostream Stream(Assignment.Text);
      A->getExpression()->dump(Stream);
      Stream.flush();
    }
    Result.OutputSections.emplace_back(
        std::make_shared<eld::LDYAML::Assignment>(std::move(Assignment)));
  };
  for (const Assignment *A : Module.getScript().getAssignments()) {
    if (A->getLevel() == Assignment::Level::BeforeSections)
      AddAssignment(A);
  }
  for (auto *I : Module.getScript().getSectionMap().getOutputSections()) {
    auto *Section = I->getSection();
    if (!(LayoutInfo->showHeaderDetails() &&
          (Section->getName() == "__ehdr__" ||
           Section->getName() == "__pHdr__")) &&
        (Section->isNullType() ||
         (!HasSectionsCmd && !I->size() && !Section->isWanted() &&
          !Section->getSize())))
      continue;
    eld::LDYAML::OutputSection Value;
    Value.Name = Section->getName().str();
    Value.Type = Section->getType();
    Value.Address = Section->getAddr();
    Value.Offset = Section->getOffset();
    Value.OutputPermissions = Section->getFlags();
    Value.Size = Section->getSize();

    // print padding from the start of the output seciton to the first fragment
    for (const GNULDBackend::PaddingT &P : Backend.getPaddingBetweenFragments(
             Section, nullptr, I->getFirstFrag())) {
      eld::LDYAML::Padding Padding;
      Padding.Name = "LINKER_SCRIPT_PADDING";
      Padding.Offset = P.StartOffset;
      Padding.PaddingValue = P.EndOffset - P.StartOffset;
      Value.Inputs.push_back(
          std::make_shared<eld::LDYAML::Padding>(std::move(Padding)));
    }
    for (auto J = I->begin(), N = I->end(); J != N; ++J) {
      ELFSection *IS = (*J)->getSection();
      for (auto *Assign : (*J)->getSymbolAssignmentsRange()) {
        std::string Text;
        {
          llvm::raw_string_ostream Stream(Text);
          Assign->getExpression()->dump(Stream, true);
        }
        eld::LDYAML::Assignment Assignment;
        Assignment.Name = Assign->getName();
        Assignment.Value = Assign->getValue();
        Assignment.Text = std::move(Text);
        Value.Inputs.push_back(
            std::make_shared<eld::LDYAML::Assignment>(std::move(Assignment)));
      }
      Fragment *Frag = nullptr;
      bool FoundFrag = false;
      if (IS && IS->hasFragments())
        Frag = IS->getFrontFragment();
      if (Frag) {
        auto Fragments = Frag->getSiblingFragments();
        auto *FragCur = std::find(Fragments.begin(), Fragments.end(), Frag);
        auto *FragEnd = Fragments.end();
        DiagnosticEngine *DiagEngine = LinkConfig.getDiagEngine();
        for (; FragCur != FragEnd; ++FragCur) {
          auto *Frag = *FragCur;
          if (Frag->getPaddingSize() > 0) {
            eld::LDYAML::Padding Padding;
            Padding.Name = "ALIGNMENT_PADDING";
            Padding.Offset =
                Frag->getOffset(DiagEngine) - Frag->getPaddingSize();
            Padding.PaddingValue = Frag->getPaddingSize();
            Value.Inputs.push_back(
                std::make_shared<eld::LDYAML::Padding>(std::move(Padding)));
          }
          auto Existing = LayoutInfo->getFragmentInfoMap().find(Frag);
          if (Existing != LayoutInfo->getFragmentInfoMap().end()) {
            eld::LDYAML::InputSection Input;
            eld::LDYAML::InputBitcodeSection BCInput;
            eld::LDYAML::InputSection *ELFInputSection = &Input;
            bool IsBitcode = false;

            auto *Info = Existing->second;
            if (Info->getSection()->hasOldInputFile())
              IsBitcode = true;

            if (!IsBitcode) {
              ELFInputSection->Name = Info->getName();
              ELFInputSection->Offset = Frag->getOffset(DiagEngine);
              ELFInputSection->Size = Frag->getSize();
            } else {
              BCInput.Name = Info->getName();
              BCInput.Offset = Frag->getOffset(DiagEngine);
              BCInput.Size = Frag->getSize();
            }
            const auto *Desc = (*J)->getInputDesc();
            if (Desc != nullptr) {
              if (!IsBitcode) {
                llvm::raw_string_ostream Stream(Input.LinkerScript);
                Desc->dumpMap(Stream, false, false);
                Stream.flush();
              } else {
                llvm::raw_string_ostream Stream(BCInput.LinkerScript);
                Desc->dumpMap(Stream, false, false);
                Stream.flush();
              }
            }
            if (!IsBitcode) {
              ELFInputSection->Type = Info->getType();
              ELFInputSection->Origin = Info->getResolvedPath();
              ELFInputSection->Alignment = Frag->getAlignment();
              ELFInputSection->InputPermissions = Info->getFlags();
            } else {
              BCInput.Type = Info->getType();
              BCInput.Origin = Info->getResolvedPath();
              BCInput.Alignment = Frag->getAlignment();
              BCInput.InputPermissions = Info->getFlags();
            }
            if (IsBitcode)
              BCInput.BitcodeOrigin =
                  Info->getSection()
                      ->getOldInputFile()
                      ->getInput()
                      ->decoratedPath(LayoutInfo->showAbsolutePath());
            LayoutInfo->sortFragmentSymbols(Info);
            for (auto *K : Info->Symbols) {
              eld::InputFile *RO =
                  K->getResolveInfo() ? K->getResolveInfo()->getResolvedOrigin()
                                      : nullptr;
              if (!RO->isBitcode() && (RO->getInput()->decoratedPath(
                                           LayoutInfo->showAbsolutePath()) !=
                                       Info->getResolvedPath()))
                continue;
              if (IsBitcode) {
                BCInput.Symbols.push_back(
                    {K->getNameData(), K->getType(), K->getBinding(),
                     K->getSize(),
                     (llvm::yaml::Hex64)LayoutInfo->calculateSymbolValue(
                         K, Module),
                     getSetAddressByStr(K->getResolveInfo())});
                continue;
              }
              ELFInputSection->Symbols.push_back(
                  {K->getNameData(), K->getType(), K->getBinding(),
                   K->getSize(),
                   (llvm::yaml::Hex64)LayoutInfo->calculateSymbolValue(K,
                                                                       Module),
                   getSetAddressByStr(K->getResolveInfo())});
            }
            if (IsBitcode && !BCInput.Symbols.empty())
              Value.Inputs.emplace_back(
                  std::make_shared<eld::LDYAML::InputBitcodeSection>(
                      std::move(BCInput)));
            else
              Value.Inputs.emplace_back(
                  std::make_shared<eld::LDYAML::InputSection>(
                      std::move(Input)));
          }
          FoundFrag = true;
        }
      }
      if (!FoundFrag && (*J)->getInputDesc()) {
        eld::LDYAML::LinkerScriptRule EmptyRule;
        const auto *Desc = (*J)->getInputDesc();
        llvm::raw_string_ostream Stream(EmptyRule.LinkerScript);
        Desc->dumpMap(Stream, false, false);
        Stream.flush();
        Value.Inputs.push_back(std::make_shared<eld::LDYAML::LinkerScriptRule>(
            std::move(EmptyRule)));
      }
      // print padding between current rule and next rule or end
      const RuleContainer *NextRuleWithContent = (*J)->getNextRuleWithContent();
      if ((*J)->hasContent())
        for (const GNULDBackend::PaddingT &P :
             Backend.getPaddingBetweenFragments(
                 Section, (*J)->getLastFrag(),
                 NextRuleWithContent ? NextRuleWithContent->getFirstFrag()
                                     : nullptr)) {
          eld::LDYAML::Padding Padding;
          Padding.Name = "LINKER_SCRIPT_PADDING";
          Padding.Offset = P.StartOffset;
          Padding.PaddingValue = P.EndOffset - P.StartOffset;
          Value.Inputs.push_back(
              std::make_shared<eld::LDYAML::Padding>(std::move(Padding)));
        }
    }
    Result.OutputSections.emplace_back(
        std::make_shared<eld::LDYAML::OutputSection>(std::move(Value)));
    I->forEachPostOutputSectionAssignment(AddAssignment);
  }
  Module::const_obj_iterator Obj, ObjEnd = Module.objEnd();
  for (Obj = Module.objBegin(); Obj != ObjEnd; ++Obj) {
    ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(*Obj);
    if (ObjFile->isInternal())
      continue;
    for (auto &Sect : ObjFile->getSections()) {
      if (Sect->isBitcode())
        continue;
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      if (!Section->isIgnore() && !Section->isDiscard())
        continue;
      if (!Section->hasSectionData()) {
        auto Existing = LayoutInfo->getSectionInfoMap().find(Section);
        if (Existing == LayoutInfo->getSectionInfoMap().end())
          continue;
        eld::LDYAML::DiscardedSection DS;
        eld::LDYAML::DiscardedSection *ELFDiscardedSection = &DS;
        ELFDiscardedSection->Name = Section->getName().str();
        ELFDiscardedSection->Size = Section->getSize();
        ELFDiscardedSection->Type = Section->getType();
        ELFDiscardedSection->Origin =
            Existing->second->getInput()->decoratedPath(
                LayoutInfo->showAbsolutePath());
        ELFDiscardedSection->Alignment = Section->getAddrAlign();
        ELFDiscardedSection->InputPermissions = Section->getFlags();
        Result.DiscardedSectionGroups.emplace_back(
            std::make_shared<eld::LDYAML::DiscardedSection>(std::move(DS)));
        continue;
      }
      for (auto &F : Section->getFragmentList()) {
        auto Existing = LayoutInfo->getFragmentInfoMap().find(F);
        if (Existing == LayoutInfo->getFragmentInfoMap().end())
          continue;
        eld::LDYAML::DiscardedSection DS;
        eld::LDYAML::DiscardedSection *ELFDiscardedSection = &DS;
        auto *Info = Existing->second;
        ELFDiscardedSection->Name = Info->getName();
        ELFDiscardedSection->Size = F->getSize();
        ELFDiscardedSection->Type = Info->getType();
        ELFDiscardedSection->Origin = Info->getResolvedPath();
        ELFDiscardedSection->Alignment = F->getAlignment();
        ELFDiscardedSection->InputPermissions = Info->getFlags();
        LayoutInfo->sortFragmentSymbols(Info);
        for (auto *K : Info->Symbols)
          ELFDiscardedSection->Symbols.push_back({K->getNameData(),
                                                  K->getType(), K->getBinding(),
                                                  K->getSize(), 0, ""});
        Result.DiscardedSections.emplace_back(
            std::make_shared<eld::LDYAML::DiscardedSection>(std::move(DS)));
      }
    }
  }
  for (auto &G : Module.getNamePool().getGlobals()) {
    ResolveInfo *Info = G.getValue();
    if (Info->isCommon() && (Info->getOutputSymbol()->shouldIgnore())) {
      eld::LDYAML::Common S;
      S.Name = LayoutInfo->showSymbolName(Info->getNameData());
      S.Size = Info->getSize();
      InputFile *Input = Info->getResolvedOrigin();
      if (Input != nullptr)
        S.InputPath = LayoutInfo->getPath(Input->getInput());
      if (Input->getInput()->isArchiveMember())
        S.InputName = Input->getInput()->getName();
      Result.DiscardedCommons.emplace_back(S);
    }
  }
  const std::vector<ELFSegment *> &Segments =
      Backend.getELFSegmentTable().getSegments();
  int SegNum = 0;
  for (auto &Seg : Segments) {
    ++SegNum;
    eld::LDYAML::LoadRegion L;
    L.SegmentName = Seg->getName();
    if (L.SegmentName.empty())
      L.SegmentName = "Segment #" + std::to_string(SegNum);
    L.Type = Seg->getType();
    L.VirtualAddress = Seg->getVaddr();
    L.PhysicalAddress = Seg->getPaddr();
    L.FileOffset = Seg->getOffset();
    L.SegPermission = Seg->getFlag();
    L.FileSize = Seg->getFilesz();
    L.MemorySize = Seg->getMemsz();
    L.Alignment = Seg->getAlign();
    for (auto &Sec : Seg->getSections())
      L.Sections.push_back(Sec->getName().str());
    Result.LoadRegions.push_back(L);
  }
  const GeneralOptions::CrefTableType &Table =
      LinkConfig.getOptions().getCrefTable();
  std::vector<const ResolveInfo *> SymVector;
  GeneralOptions::CrefTableType::const_iterator Itr = Table.begin(),
                                                Ite = Table.end();
  for (; Itr != Ite; Itr++)
    SymVector.push_back(Itr->first);

  std::sort(SymVector.begin(), SymVector.end(),
            [](const ResolveInfo *A, const ResolveInfo *B) {
              return (std::string(A->getNameData()) <
                      std::string(B->getNameData()));
            });

  for (const auto *I : SymVector) {
    eld::LDYAML::CRef C;

    const std::vector<std::pair<const InputFile *, bool>> RefSites =
        Table.find(I)->second;

    C.SymbolName = I->getNameData();

    for (auto J : RefSites) {
      if (J.second)
        continue;
      C.FileRefs.push_back(J.first->getInput()->decoratedPath());
    }
    Result.CrossReferences.push_back(C);
  }

  getTrampolineMap(Module, Result.TrampolinesGenerated);

  return Result;
}

void eld::YamlLayoutPrinter::getTrampolineMap(
    eld::Module &Module, std::vector<eld::LDYAML::TrampolineInfo> &R) {
  for (auto *OutputSection :
       Module.getScript().getSectionMap().getOutputSections()) {
    eld::LDYAML::TrampolineInfo TInfo;
    TInfo.OutputSectionName = OutputSection->getName().str();
    if (!OutputSection->getNumBranchIslands())
      continue;
    bool HasBranchIsland = false;
    for (auto *BI : OutputSection->getBranchIslands()) {
      eld::LDYAML::Trampoline T;
      // ARMv7 uses the same branch island interface, but some of the stuff
      // that exists in branch island interface are not stored by the ARM
      // backend.
      if (!BI->getStub())
        continue;

      if (!BI->getStub()->getSymInfo())
        continue;

      if (!BI->getStub()->getSavedSymInfo())
        continue;
      HasBranchIsland = true;

      // Name of the trampoline.
      T.Name = BI->getStub()->getSymInfo()->getNameData();
      // The file where the source is located.
      eld::Relocation *OrigRelocation = BI->getOrigRelocation();
      Fragment *PatchFrag = OrigRelocation->getTargetRef()->getFragment();
      T.From = PatchFrag->getOwningSection()->getName().str();
      {
        auto Existing = LayoutInfo->getFragmentInfoMap().find(PatchFrag);
        if (Existing != LayoutInfo->getFragmentInfoMap().end()) {
          auto *Info = Existing->second;
          for (auto *K : Info->Symbols) {
            if (!K->isSection())
              T.FromSymbols.push_back(
                  {K->getNameData(), K->getType(), K->getSize()});
          }
        }
      }
      T.FromFile = PatchFrag->getOwningSection()
                       ->getInputFile()
                       ->getInput()
                       ->decoratedPath(LayoutInfo->showAbsolutePath());
      T.To = BI->getStub()->getSavedSymInfo()->getNameData();
      if (!BI->getStub()->getSavedSymInfo()->isAbsolute()) {
        T.ToSection = BI->getStub()
                          ->getSavedSymInfo()
                          ->getOutputSymbol()
                          ->getFragRef()
                          ->getFragment()
                          ->getOutputELFSection()
                          ->getName()
                          .str();
      } else {
        T.ToSection = "No Section";
      }
      T.ToFile = BI->getStub()
                     ->getSavedSymInfo()
                     ->getResolvedOrigin()
                     ->getInput()
                     ->decoratedPath(LayoutInfo->showAbsolutePath());
      T.Addend = BI->getAddend();
      {
        if (BI->getStub()->getSavedSymInfo()->isLocal()) {
          Fragment *ToFrag = BI->getStub()
                                 ->getSavedSymInfo()
                                 ->getOutputSymbol()
                                 ->getFragRef()
                                 ->getFragment();
          auto Existing = LayoutInfo->getFragmentInfoMap().find(ToFrag);
          if (Existing != LayoutInfo->getFragmentInfoMap().end()) {
            auto *Info = Existing->second;
            for (auto *K : Info->Symbols) {
              if (!K->isSection())
                T.ToSymbols.push_back(
                    {K->getNameData(), K->getType(), K->getSize()});
            }
          }
        }
      }
      std::set<Fragment *> RSet;

      for (auto &Reloc : BI->getReuses()) {
        eld::LDYAML::Reuse R;
        Fragment *F = Reloc->getTargetRef()->getFragment();
        if (RSet.find(F) != RSet.end())
          continue;
        RSet.insert(F);
        R.From = F->getOwningSection()->getName().str();
        auto Existing = LayoutInfo->getFragmentInfoMap().find(F);
        if (Existing != LayoutInfo->getFragmentInfoMap().end()) {
          auto *Info = Existing->second;
          for (auto *K : Info->Symbols) {
            if (!K->isSection())
              R.Symbols.push_back(
                  {K->getNameData(), K->getType(), K->getSize()});
          }
        }
        R.FromFile =
            F->getOwningSection()->getInputFile()->getInput()->decoratedPath(
                LayoutInfo->showAbsolutePath());
        R.Addend = Reloc->getAddend();
        T.Uses.push_back(R);
      }
      TInfo.Trampolines.push_back(T);
    }
    if (!HasBranchIsland)
      continue;
    R.push_back(TInfo);
  }
}

uint64_t YamlLayoutPrinter::getEntryAddress(eld::Module const &CurModule,
                                            GNULDBackend const &Backend) {
  /// getEntryPoint
  llvm::StringRef EntryName = Backend.getEntry();
  uint64_t Result = 0x0;

  if (string::isValidCIdentifier(EntryName)) {
    const LDSymbol *EntrySymbol =
        CurModule.getNamePool().findSymbol(EntryName.str());
    if (!EntrySymbol)
      return (Result = 0);
    Result = EntrySymbol->getValue();
  } else {
    if (EntryName.getAsInteger(0, Result)) {
      return (Result = 0);
    }
  }
  return Result;
}

void YamlLayoutPrinter::printLayout(eld::Module &Module,
                                    GNULDBackend const &Backend) {
  DiagnosticEngine *DiagEngine = LinkConfig.getDiagEngine();
  // Open Trampoline Map file.
  if (!LinkConfig.getOptions().getTrampolineMapFile().empty()) {
    std::string File = LinkConfig.getOptions().getTrampolineMapFile().str();
    std::error_code Error;
    TrampolineLayoutFile =
        new llvm::raw_fd_ostream(File, Error, llvm::sys::fs::OF_None);
    if (Error) {
      DiagEngine->raise(Diag::fatal_unwritable_output)
          << File << Error.message();
      exit(1);
    }
  }

  auto Yaml = buildYaml(Module, Backend);
  llvm::ArrayRef<std::string> MapStyles = LinkConfig.getOptions().getMapStyle();
  if (std::find(MapStyles.begin(), MapStyles.end(), "compressed") ==
      MapStyles.end()) {
    yaml::Output Yout(getOutputStream());
    Yout << Yaml;
    getOutputStream().flush();
    if (TrampolineLayoutFile) {
      yaml::Output Tout(*TrampolineLayoutFile);
      Tout << Yaml.TrampolinesGenerated;
      TrampolineLayoutFile->flush();
    }
    return;
  }

  if (TrampolineLayoutFile) {
    yaml::Output Tout(*TrampolineLayoutFile);
    Tout << Yaml.TrampolinesGenerated;
    TrampolineLayoutFile->flush();
  }
#if LLVM_ENABLE_ZLIB == 1 && HAVE_LIBZ
  std::string Buf;
  llvm::SmallString<128> CompressedData;
  llvm::raw_string_ostream OS(Buf);
  yaml::Output Yout(OS);
  Yout << Yaml;
  OS.flush();
  auto E = llvm::zlib::compress(OS.str(), CompressedData,
                                llvm::zlib::BestSizeCompression);
  if (E) {
    DiagEngine->raise(Diag::unable_to_compress)
        << LinkConfig.getOptions().getMapFile();
    return;
  }
  getOutputStream() << CompressedData;
#else
  yaml::Output Yout(getOutputStream());
  Yout << Yaml;
#endif

  getOutputStream().flush();
}
