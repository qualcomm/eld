//===- TextLayoutPrinter.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/LayoutMap/TextLayoutPrinter.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Config/Version.h"
#include "eld/Core/Linker.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/MsgHandler.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/FragUtils.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Fragment/MergeDataFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Fragment/TimingFragment.h"
#include "eld/Input/ArchiveFile.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/Input.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/PluginAPI/LinkerWrapper.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/TimingSection.h"
#include "eld/Readers/TimingSlice.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/ExternCmd.h"
#include "eld/Script/MemoryCmd.h"
#include "eld/Script/OutputSectData.h"
#include "eld/Script/OverlayDesc.h"
#include "eld/Script/PhdrsCmd.h"
#include "eld/Script/ScriptFile.h"
#include "eld/Script/ScriptSymbol.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/SymbolContainer.h"
#include "eld/Script/VersionScript.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/SymbolResolver/NamePool.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/Relocator.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/raw_ostream.h"
#include <filesystem>
#include <optional>
#include <string>

using namespace eld;

//===----------------------------------------------------------------------===//
// TextLayoutPrinter
// FIXME: It might be better to make layoutInfo
// as a const reference, as then there would be no
// risk of nullptr dereference when accessing
// layoutInfo.
TextLayoutPrinter::TextLayoutPrinter(LinkerConfig &Config,
                                     eld::LayoutInfo *Layout)
    : LinkConfig(Config), LayoutInfo(Layout) {}

eld::Expected<void> TextLayoutPrinter::init() {
  const GeneralOptions &Options = LinkConfig.getOptions();
  if (Options.getPrintMap())
    return {};
  std::error_code Error;
  // Check if a map file was provided in Linker arguments and open it for
  // writing.
  if (!Options.getMapFile().empty()) {
    std::string LayoutFileName = Options.getMapFile();
    if (!Options.isDefaultMapStyleText())
      LayoutFileName += ".txt";
    LayoutFile = std::make_unique<llvm::raw_fd_ostream>(LayoutFileName, Error,
                                                        llvm::sys::fs::OF_None);
    Buffer = std::make_unique<llvm::raw_string_ostream>(Storage);
    // Check if a map file was provided in Linker arguments and an error
    // occured, then write error to standard error and exit with code 1.
    if (Error) {
      return std::make_unique<plugin::DiagnosticEntry>(
          plugin::FatalDiagnosticEntry(
              Diag::fatal_unwritable_output,
              {Options.getMapFile(), Error.message()}));
    }
  }
  return {};
}

// Flush memory map contents to provided map file or return error if any.
llvm::raw_ostream &TextLayoutPrinter::getOutputStream() const {
  if (Buffer)
    return *Buffer;
  return llvm::errs();
}

void TextLayoutPrinter::printOnlyLayoutSection(GNULDBackend const &Backend,
                                               const OutputSectionEntry *OS,
                                               bool UseColor) {
  const ELFSection *Section = OS->getSection();
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  getOutputStream() << "\n";
  getOutputStream() << Section->getName() << "\t0x";
  getOutputStream().write_hex(Section->getSize());
  getOutputStream() << "\t# Alignment: 0x";
  getOutputStream().write_hex(Section->getAddrAlign());
  if (OS->getProlog().hasSubAlign()) {
    getOutputStream() << ", SubAlign: 0x";
    getOutputStream().write_hex(OS->getProlog().getSubAlign().resultOrZero());
  }
  if (Section->isAlloc())
    printSegments(Backend, OS);
  getOutputStream() << "\n";

  if (UseColor)
    getOutputStream().resetColor();

  printInsertPlacement(OS);

  auto Info = LayoutInfo->getPluginInfo().find(Section);
  if (Info == LayoutInfo->getPluginInfo().end())
    return;
  for (auto &P : Info->second) {
    getOutputStream() << "# " << P->getName() << "\t" << P->getLibraryName()
                      << "\t" << P->getPluginType() << "\t"
                      << P->getPluginOptions() << "\n";
  }
}

void TextLayoutPrinter::printStat(llvm::StringRef S, uint64_t Stats) {
  if (!Stats)
    return;
  getOutputStream() << "# " << S << " : " << Stats << "\n";
}

void TextLayoutPrinter::printStat(llvm::StringRef S,
                                  const std::string &Stat) const {
  if (Stat.empty())
    return;
  getOutputStream() << "# " << S << " : " << Stat << "\n";
}

void TextLayoutPrinter::printPluginStats(
    const std::vector<std::pair<std::string, std::string>> &Stats,
    Plugin *P) const {
  for (auto &It : Stats) {
    getOutputStream() << "# " << It.first << ": " << It.second << " "
                      << P->getPluginName();
    getOutputStream() << "\n";
  }
}

void TextLayoutPrinter::printStats(const LayoutInfo::Stats &L,
                                   const Module &Module) {
  const ObjectLinker &ObjLinker = *(Module.getLinker()->getObjectLinker());
  const GNULDBackend &Backend = Module.getBackend();
  if (!L.hasStats())
    return;
  getOutputStream() << "# "
                    << "LinkStats Begin"
                    << "\n";
  if (LayoutInfo->showLinkStatsDetails())
    getOutputStream() << "# Detailed link stats enabled\n";
  printStat("ObjectFiles", L.InputFiles.NumElfObjectFiles);
  printStat("ExecutableFiles", L.InputFiles.NumElfExecutableFiles);
  printStat("LinkerScripts", L.InputFiles.NumLinkerScripts);
  printStat("SharedObjects", L.InputFiles.NumSharedObjectFiles);
  printStat("SymDefFiles", L.InputFiles.NumSymDefFiles);
  printStat("ThreadCount", L.NumThreads);
  printStat("ArchiveFiles", L.InputFiles.NumArchiveFiles);
  printStat("GroupTraversals", L.InputFiles.NumGroupTraversal);
  printStat("BitcodeFiles", L.InputFiles.NumBitCodeFiles);
  printStat("NumInputSections", ObjLinker.getAllInputSections().size());
  printStat("ZeroSizedSections", L.Sections.NumZeroSizedSection);
  printStat("SectionsGarbageCollected", L.NumSectionsGarbageCollected);
  printStat("ZeroSizedSectionsGarbageCollected",
            L.NumZeroSizedSectionsGarbageCollected);
  printStat("RetainedSections", L.NumRetainedSections);
  printTotalSymbolStats(Module);
  printDiscardedSymbolStats(Module);
  printStat("NumLinkerScriptRules", L.NumLinkerScriptRules);
  printStat("NumOutputSections", L.NumOutputSections);
  printStat("NumGOTEntries", Backend.GOTEntriesCount());
  printStat("NumPLTEntries", Backend.PLTEntriesCount());
  printStat("NumPlugins", L.NumPlugins);
  printStat("NumOrphans", L.NumOrphans);
  printStat("NumTrampolines", L.NumTrampolines);
  printStat("NoRuleMatches", L.NumNoRuleMatch);
  printStat("NumNOLOADSections", Backend.NOLOADSectionsCount());
  printStat("NumSegments", Backend.getELFSegmentTable().size());
  if (L.OutputFileSize)
    printStat("OutputFileSize",
              std::to_string(L.OutputFileSize.value()) + " bytes");

  printStat("LinkTime", L.LinkTime);
  for (auto &W : LayoutInfo->getPlugins()) {
    Plugin *P = W->getPlugin();
    printPluginStats(P->getPluginLinkStats(), P);
  }
  LayoutInfo->printStats((void *)(&Module), getOutputStream());
  getOutputStream() << "# "
                    << "LinkStats End"
                    << "\n";
}

void TextLayoutPrinter::printSegments(GNULDBackend const &Backend,
                                      const OutputSectionEntry *OS) {
  const auto &Segments = Backend.getSegmentsForSection(OS);
  if (!Segments.size())
    return;
  std::ostringstream Output;
  std::for_each(Segments.begin(), Segments.end() - 1,
                [&Output](const ELFSegment *Seg) {
                  Output << Seg->getSpec()->getName() << ", ";
                });
  if (!Segments.back()->getSpec())
    Output << Segments.back()->getName();
  else
    Output << Segments.back()->getSpec()->getName();
  getOutputStream() << ", Segments : [ " << Output.str() << " ]";
}

void TextLayoutPrinter::printMemoryRegions(GNULDBackend const &Backend,
                                           const OutputSectionEntry *OS) {
  if (!OS->getEpilog().hasRegion())
    return;

  std::string VMARegionName = OS->getEpilog().getRegion().getDecoratedName();
  std::optional<std::string> LMARegionName;
  // If LMA is set on the output section those sections are not
  // added to the default LMA region which is nothing but the
  // alias VMA region
  if (!OS->getProlog().hasLMA()) {
    if (OS->getEpilog().hasLMARegion())
      LMARegionName = OS->getEpilog().getLMARegion().getDecoratedName();
    else
      LMARegionName = VMARegionName;
  }
  getOutputStream() << ", Memory : [" << VMARegionName;
  if (LMARegionName)
    getOutputStream() << ", " << LMARegionName;
  getOutputStream() << "]";
}

void TextLayoutPrinter::printInsertPlacement(
    const OutputSectionEntry *OS) const {
  const auto &Epilog = OS->getEpilog();
  if (!Epilog.hasInsert())
    return;
  getOutputStream() << "# INSERT "
                    << (Epilog.getInsertPlacement() ==
                                OutputSectDesc::Epilog::InsertPlacement::After
                            ? "AFTER "
                            : "BEFORE ")
                    << Epilog.getInsertTarget()->getName();
  const auto *Desc = OS->getOutputSectDesc();
  if (Desc && Desc->hasInputFileInContext())
    getOutputStream() << " # " << Desc->getContext();
  getOutputStream() << "\n";
}

// Print section information like name, address, offset, size, alignment,
// etc. based on the section type.
void TextLayoutPrinter::printSection(GNULDBackend const &Backend,
                                     const OutputSectionEntry *OS,
                                     bool UseColor) {
  if (LayoutInfo->showOnlyLayout()) {
    printOnlyLayoutSection(Backend, OS, UseColor);
    return;
  }
  const ELFSection *Section = OS->getSection();
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  getOutputStream() << "\n";
  getOutputStream() << Section->getName();
  if (Backend.getModule().isLinkStateBeforeLayout()) {
    getOutputStream() << "\n";
    return;
  }
  getOutputStream() << "\t0x";
  if (Section->isAlloc())
    getOutputStream().write_hex(Section->getAddr());
  else
    getOutputStream().write_hex(Section->getOffset());

  getOutputStream() << "\t0x";
  getOutputStream().write_hex(Section->getSize());

  getOutputStream() << " # Offset: 0x";
  getOutputStream().write_hex(Section->getOffset());

  if (Section->isAlloc()) {
    getOutputStream() << ", LMA: 0x";
    getOutputStream().write_hex(Section->getPAddr());
  }

  // Print alignment
  getOutputStream() << ", Alignment: 0x";
  getOutputStream().write_hex(Section->getAddrAlign());

  // Print SubAlign if present
  if (OS->getProlog().hasSubAlign()) {
    getOutputStream() << ", SubAlign: 0x";
    getOutputStream().write_hex(OS->getProlog().getSubAlign().resultOrZero());
  }

  // Print flags
  getOutputStream() << ", Flags: "
                    << ELFSection::getELFPermissionsStr(Section->getFlags());

  getOutputStream() << ", Type: "
                    << Backend.getSectionTypeName(Section->getType());

  if (Section->isAlloc()) {
    printSegments(Backend, OS);
    printMemoryRegions(Backend, OS);
  }

  getOutputStream() << "\n";

  if (UseColor)
    getOutputStream().resetColor();

  printInsertPlacement(OS);

  if (OS->getTotalTrampolineCount()) {
    getOutputStream() << "# NumTrampolines: " << OS->getTotalTrampolineCount();
    getOutputStream() << "\n";
  }

  LayoutInfo->printStats((void *)(OS), getOutputStream());

  auto Info = LayoutInfo->getPluginInfo().find(Section);
  if (Info == LayoutInfo->getPluginInfo().end())
    return;
  for (auto &P : Info->second) {
    getOutputStream() << "# " << P->getName() << "\t" << P->getLibraryName()
                      << "\t" << P->getPluginType() << "\t"
                      << P->getPluginOptions() << "\n";
  }
}

// Print Linker Plugin information for all available Plugin types.
void TextLayoutPrinter::printGlobalPluginInfo(Module &M, bool UseColor) {
  LinkerScript::PluginVectorT PluginListForSectionMatcher =
      M.getScript().getPluginForType(plugin::Plugin::Type::SectionMatcher);
  LinkerScript::PluginVectorT PluginListForSectionIterator =
      M.getScript().getPluginForType(plugin::Plugin::Type::SectionIterator);
  LinkerScript::PluginVectorT PluginListForOutputSectionIterator =
      M.getScript().getPluginForType(
          plugin::Plugin::Type::OutputSectionIterator);
  LinkerScript::PluginVectorT PluginListForMemorySize =
      M.getScript().getPluginForType(plugin::Plugin::Type::ControlMemorySize);
  LinkerScript::PluginVectorT PluginListForFileSize =
      M.getScript().getPluginForType(plugin::Plugin::Type::ControlFileSize);
  const LinkerScript::PluginVectorT &UniversalPlugins =
      M.getPluginManager().getUniversalPlugins();

  bool hasPluginInfo =
      !UniversalPlugins.empty() || !PluginListForSectionMatcher.empty() ||
      !PluginListForSectionIterator.empty() ||
      !PluginListForOutputSectionIterator.empty() ||
      !PluginListForMemorySize.empty() || !PluginListForFileSize.empty();
  if (!hasPluginInfo)
    return;

  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  getOutputStream() << "Linker Plugin Information"
                    << "\n";
  if (UseColor)
    getOutputStream().resetColor();

  auto PrintPlugin = [this](const Plugin &P) {
    std::string Features;
    if (P.isDefaultPlugin())
      Features += "[autoloaded]";
    getOutputStream() << "\t" << "\t" << P.getName() << "\t"
                      << P.getLibraryName() << "\t" << P.getPluginType() << "\t"
                      << P.getPluginOptions() << Features << "\n";
  };

  if (UniversalPlugins.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "Linker Plugins" << "\n";
    for (auto &P : UniversalPlugins)
      PrintPlugin(*P);
  }
  if (PluginListForSectionMatcher.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "SectionMatcher Plugins"
                      << "\n";
    for (auto &P : PluginListForSectionMatcher)
      PrintPlugin(*P);
  }
  if (PluginListForSectionIterator.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "SectionIterator Plugins"
                      << "\n";
    for (auto &P : PluginListForSectionIterator)
      PrintPlugin(*P);
  }
  if (PluginListForOutputSectionIterator.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "Output SectionIterator Plugins"
                      << "\n";
    for (auto &P : PluginListForOutputSectionIterator)
      PrintPlugin(*P);
  }
  if (PluginListForMemorySize.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "Memory Size Plugin(s)"
                      << "\n";
    for (auto &P : PluginListForMemorySize)
      PrintPlugin(*P);
  }
  if (PluginListForFileSize.size()) {
    getOutputStream() << "\t";
    getOutputStream() << "File Size Plugin(s)"
                      << "\n";
    for (auto &P : PluginListForFileSize)
      PrintPlugin(*P);
  }

  if (!M.getScript().getPluginRunList().size())
    return;
  getOutputStream() << "Linker Plugin Run Information"
                    << "\n";
  int Index = 0;
  for (auto &P : M.getScript().getPluginRunList()) {
    getOutputStream() << "#" << ++Index << "\t";
    PrintPlugin(*P);
  }
}

bool TextLayoutPrinter::printChangeOutputSectionPluginOpDetailed(
    PluginOp *Pop) {
  ChangeOutputSectionPluginOp *Op =
      llvm::dyn_cast<ChangeOutputSectionPluginOp>(Pop);
  if (!Op)
    return false;
  // If the Op does not have a modified rule then that implies the output
  // section was not changed due to some reason. For example, if an invalid
  // output section was provided to the change output section API.
  if (!Op->getModifiedRule())
    return true;
  ELFSection *S = Op->getELFSection();
  getOutputStream() << "#\tSection :" << S->getName() << "\t";
  if (S->hasOldInputFile()) {
    getOutputStream() << getDecoratedPath(S->getOldInputFile()->getInput());
  } else {
    getOutputStream() << getDecoratedPath(S->getInputFile()->getInput());
  }
  getOutputStream() << "\n";
  getOutputStream() << "#\tOriginal Rule : ";
  RuleContainer *Orig = Op->getOrigRule();
  if (Orig && Orig->getInputDesc())
    Orig->getInputDesc()->dumpMap(getOutputStream());
  getOutputStream() << "#\tModified Rule : ";
  RuleContainer *Mod = Op->getModifiedRule();
  if (Mod->getInputDesc())
    Mod->getInputDesc()->dumpMap(getOutputStream());
  return true;
}

bool TextLayoutPrinter::printAddChunkPluginOp(PluginOp *Pop) const {
  AddChunkPluginOp *Op = llvm::dyn_cast<AddChunkPluginOp>(Pop);
  if (!Op)
    return false;
  ELFSection *S = Op->getFrag()->getOwningSection();
  getOutputStream() << "#\tSection :" << S->getName() << "\t";
  if (S->hasOldInputFile()) {
    getOutputStream() << getDecoratedPath(S->getOldInputFile()->getInput());
  } else {
    getOutputStream() << getDecoratedPath(S->getInputFile()->getInput());
  }
  getOutputStream() << "\n";
  getOutputStream() << "#\tRule : ";
  RuleContainer *Orig = Op->getRule();
  if (Orig->getInputDesc())
    Orig->getInputDesc()->dumpMap(getOutputStream());
  return true;
}

bool TextLayoutPrinter::printRemoveChunkPluginOp(PluginOp *Pop) const {
  RemoveChunkPluginOp *Op = llvm::dyn_cast<RemoveChunkPluginOp>(Pop);
  if (!Op)
    return false;
  ELFSection *S = Op->getFrag()->getOwningSection();
  getOutputStream() << "#\tSection :" << S->getName() << "\t";
  if (S->hasOldInputFile()) {
    getOutputStream() << getDecoratedPath(S->getOldInputFile()->getInput());
  } else {
    getOutputStream() << getDecoratedPath(S->getInputFile()->getInput());
  }
  getOutputStream() << "\n";
  getOutputStream() << "#\tRule : ";
  RuleContainer *Orig = Op->getRule();
  if (Orig->getInputDesc())
    Orig->getInputDesc()->dumpMap(getOutputStream());
  return true;
}

bool TextLayoutPrinter::printUpdateChunksPluginOp(PluginOp *Pop) const {
  UpdateChunksPluginOp *Op = llvm::dyn_cast<UpdateChunksPluginOp>(Pop);
  if (!Op)
    return false;
  return true;
}

bool TextLayoutPrinter::printUpdateRulePluginOp(PluginOp *Pop) const {
  UpdateRulePluginOp *Op = llvm::dyn_cast<UpdateRulePluginOp>(Pop);
  if (!Op)
    return false;
  return true;
}

bool TextLayoutPrinter::printResetOffsetPluginOp(PluginOp *Op) const {
  auto *R = llvm::dyn_cast<ResetOffsetPluginOp>(Op);
  if (!R)
    return false;
  getOutputStream() << "\tSection: " << R->getOutputSection()->getName()
                    << " OldOffset: " << R->getOldOffset() << "\n";
  return true;
}

bool TextLayoutPrinter::printRelocationDataPluginOp(eld::Module &M,
                                                    PluginOp *Pop) const {
  auto *Op = llvm::dyn_cast<RelocationDataPluginOp>(Pop);
  if (!Op)
    return false;
  const auto *R = Op->getRelocation();
  if (const auto *F = R->getTargetRef()) {
    const auto *S = F->getFragment()->getOwningSection();
    getOutputStream() << "#\tFile: "
                      << getDecoratedPath(S->getInputFile()->getInput())
                      << "\tSection: " << S->getName() << "\tOffset: 0x";
    getOutputStream().write_hex(F->getFragment()->getOffset() + F->getOffset());
    getOutputStream() << "\n";
  }
  getOutputStream() << "#\tType: "
                    << M.getBackend().getRelocator()->getName(R->getType())
                    << "\n";
  getOutputStream() << "#\tOriginal: 0x";
  getOutputStream().write_hex(R->getTarget());
  uint64_t RelocationData;
  bool RelocDataFound = M.getRelocationDataForSync(R, RelocationData);
  ASSERT(RelocDataFound, "Relocation data must be available");
  if (RelocDataFound) {
    getOutputStream() << "\tUpdated: 0x";
    getOutputStream().write_hex(RelocationData);
  }
  getOutputStream() << "\n";
  return true;
}

bool TextLayoutPrinter::printChunkOps(PluginOp *Pop) const {
  if (printAddChunkPluginOp(Pop))
    return true;
  if (printRemoveChunkPluginOp(Pop))
    return true;
  if (printUpdateChunksPluginOp(Pop))
    return true;
  if (printResetOffsetPluginOp(Pop))
    return true;
  return false;
}

void TextLayoutPrinter::printPluginInfo(eld::Module &M) {
  if (!LayoutInfo->getPlugins().size())
    return;
  getOutputStream() << "# Detailed Plugin information "
                    << "\n";
  int PluginCount = 0;
  for (auto &W : LayoutInfo->getPlugins()) {
    eld::Plugin *Plugin = W->getPlugin();
    getOutputStream() << "# Plugin #" << PluginCount << "\t"
                      << Plugin->getName() << "\t" << Plugin->getLibraryName()
                      << "\n";
    int Count = 0;
    for (auto &Op : LayoutInfo->getPluginOps()[W]) {
      getOutputStream() << "#\tModification #" << ++Count;
      std::string Annotation = Op->getAnnotation();
      if (!Annotation.empty())
        Annotation = ", Comment : " + Annotation;
      getOutputStream() << "\t{" << Op->getPluginOpStr() << Annotation << "}"
                        << "\n";
      if (printChangeOutputSectionPluginOpDetailed(Op))
        continue;
      if (printResetOffsetPluginOp(Op))
        continue;
      if (printChunkOps(Op))
        continue;
      if (printRelocationDataPluginOp(M, Op))
        continue;
    }
  }
}

// Print the padding information to the Map file.
void TextLayoutPrinter::printOnlyLayoutPadding(ELFSection *Section,
                                               int64_t StartOffset, int64_t Sz,
                                               int64_t FillValue,
                                               bool IsAlignment,
                                               bool UseColor) const {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::RED);
  getOutputStream() << "PADDING";
  if (IsAlignment)
    getOutputStream() << "_ALIGNMENT";
  getOutputStream() << "\t0x";
  getOutputStream().write_hex(Sz);
  getOutputStream() << "\t";
  getOutputStream() << "0x";
  getOutputStream().write_hex(FillValue);
  getOutputStream() << "\n";
  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printPadding(ELFSection *Section, int64_t StartOffset,
                                     int64_t Sz, int64_t FillValue,
                                     bool IsAlignment, bool UseColor) const {
  if (!Sz)
    return;
  if (LayoutInfo->showOnlyLayout()) {
    printOnlyLayoutPadding(Section, StartOffset, Sz, FillValue, IsAlignment,
                           UseColor);
    return;
  }
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::RED);
  getOutputStream() << "PADDING";
  if (IsAlignment)
    getOutputStream() << "_ALIGNMENT";
  getOutputStream() << "\t0x";
  if (Section->isAlloc())
    getOutputStream().write_hex(Section->getAddr() + StartOffset);
  else
    getOutputStream().write_hex(Section->getOffset() + StartOffset);
  getOutputStream() << "\t";
  getOutputStream() << "0x";
  getOutputStream().write_hex(Sz);
  getOutputStream() << "\t";
  getOutputStream() << "0x";
  getOutputStream().write_hex(FillValue);
  getOutputStream() << "\n";
  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printMergeString(MergeableString *S, Module &M) const {
  if (S->Exclude) {
    getOutputStream() << "\n";
    return;
  }
  if (LayoutInfo->showStrings()) {
    getOutputStream() << "[ Contents: " << S->String.data() << "]";
    getOutputStream() << "\n";
  }
  for (MergeableString *Merged : LayoutInfo->getMergedStrings(S)) {
    assert(Merged->Exclude);
    ELFSection *MergedSection = Merged->Fragment->getOwningSection();
    const ELFSection *OutputSection =
        S->Fragment->getOwningSection()->getOutputSection()->getSection();
    assert(OutputSection && "Merged string must have an output section");
    getOutputStream() << "\t# ";
    getOutputStream() << MergedSection->getDecoratedName(
                             LinkConfig.getOptions())
                      << "\t0x";
    getOutputStream().write_hex(Merged->InputOffset);
    getOutputStream() << "\t"
                      << getDecoratedPath(
                             MergedSection->getInputFile()->getInput());
    getOutputStream() << " (merged into "
                      << OutputSection->getDecoratedName(
                             LinkConfig.getOptions())
                      << " at 0x";
    getOutputStream().write_hex(S->OutputOffset +
                                (OutputSection->isAlloc()
                                     ? OutputSection->getAddr()
                                     : OutputSection->getOffset()));
    getOutputStream() << ")";
    getOutputStream() << "\n";
  }
}

void TextLayoutPrinter::printMergeConstant(MergeableConstant *C,
                                           Module &M) const {
  if (C->Exclude) {
    getOutputStream() << "\n";
    return;
  }
  getOutputStream() << "\n";
  for (MergeableConstant *Merged : LayoutInfo->getMergedConstants(C)) {
    assert(Merged->Exclude);
    getOutputStream() << "	# ";
    ELFSection *S = Merged->Fragment->getOwningSection();
    getOutputStream() << S->getDecoratedName(LinkConfig.getOptions())
                      << "	0x";
    getOutputStream().write_hex(Merged->InputOffset);
    getOutputStream() << "	"
                      << getDecoratedPath(S->getInputFile()->getInput());
    getOutputStream() << "\n";
  }
}

void TextLayoutPrinter::printFragInfo(Fragment *Frag, LayoutFragmentInfo *Info,
                                      ELFSection *Section, Module &M) const {

  bool Onlylayout = LayoutInfo->showOnlyLayout() || M.isLinkStateBeforeLayout();
  std::string Type = M.getBackend().getSectionTypeName(Info->getType()).str();
  std::string Permissions = ELFSection::getELFPermissionsStr(Info->getFlags());
  std::string Path;
  if (Info->getSection()->hasOldInputFile())
    Path = getDecoratedPath(Info->getSection()->getOldInputFile()->getInput());
  else if (Info->ThisInputFile)
    Path = getDecoratedPath(Info->ThisInputFile->getInput());

  bool GC = Frag->getOwningSection()->isIgnore();
  uint32_t Alignment = Frag->getAlignment();
  const GeneralOptions &Options = LinkConfig.getOptions();
  auto PrintOneFragOrString =
      [&, this](uint32_t Size, std::optional<uint64_t> AddressOrOffset) {
        if (GC && !Onlylayout)
          getOutputStream() << "# ";
        getOutputStream() << Info->getDecoratedName(Options);
        if (!GC && !Onlylayout) {
          getOutputStream() << "\t";
          printOffsetHelper(AddressOrOffset.has_value(), [&, this]() {
            getOutputStream() << "0x";
            getOutputStream().write_hex(AddressOrOffset.value());
          });
        }
        if (GC && !Onlylayout)
          getOutputStream() << "\t<GC>";
        getOutputStream() << "\t0x";
        getOutputStream().write_hex(Size);
        getOutputStream() << "\t" << Path;
        getOutputStream() << "\t";
        getOutputStream() << "#";
        getOutputStream() << Type << "," << Permissions << "," << Alignment;
        if (Info->getSection()->hasOldInputFile())
          getOutputStream() << "," << Info->getResolvedPath();
        if (Info->getSection()->hasAnnotations()) {
          getOutputStream() << ", Annotations: "
                            << Info->getSection()->getSectionAnnotations();
        }
        if (!Onlylayout) {
          printChangeOutputSectionInfo(Info->getSection());
          printChunkOps(M, Frag);
        }
      };

  std::optional<uint64_t> AddressOrOffset;
  bool HasFragInfo =
      (M.getState() >= LinkState::ActBeforePerformingLayout);
  if (llvm::isa<MergeStringFragment>(Frag) && !M.isLinkStateBeforeLayout()) {
    auto *Strings = llvm::cast<MergeStringFragment>(Frag);
    for (MergeableString &S : Strings->getStrings()) {
      if (S.Exclude)
        continue;
      if (!GC && HasFragInfo)
        AddressOrOffset =
            S.OutputOffset +
            (Section->isAlloc() ? Section->getAddr() : Section->getOffset());
      PrintOneFragOrString(S.getSize(), AddressOrOffset);
      /// if showStrings there is still extra content to be printed on this line
      if (!LayoutInfo->showStrings())
        getOutputStream() << "\n";
      printMergeString(&S, M);
    }
  } else if (llvm::isa<MergeDataFragment>(Frag) &&
             !M.isLinkStateBeforeLayout()) {
    auto *Constants = llvm::cast<MergeDataFragment>(Frag);
    for (MergeableConstant &C : Constants->getConstants()) {
      if (C.Exclude)
        continue;
      if (!GC && HasFragInfo)
        AddressOrOffset =
            C.OutputOffset +
            (Section->isAlloc() ? Section->getAddr() : Section->getOffset());
      PrintOneFragOrString(C.getSize(), AddressOrOffset);
      printMergeConstant(&C, M);
    }
  } else {
    if (!GC && HasFragInfo)
      AddressOrOffset =
          Frag->getOffset() +
          (Section->isAlloc() ? Section->getAddr() : Section->getOffset());
    PrintOneFragOrString(Frag->getSize(), AddressOrOffset);
    getOutputStream() << "\n";
  }
}

void TextLayoutPrinter::printChangeOutputSectionInfo(
    const ELFSection *S) const {
  auto Ops = LayoutInfo->getSectionOps().find(S);
  if (Ops == LayoutInfo->getSectionOps().end())
    return;
  getOutputStream() << " [Plugin : ";
  for (auto &Op : Ops->second) {
    std::string Annotation = Op->getAnnotation();
    if (!Annotation.empty())
      Annotation = ", Comment : " + Annotation;
    getOutputStream() << "{" << Op->getPluginOpStr() << ","
                      << Op->getPluginName() << Annotation << "}";
  }
  getOutputStream() << "]";
}

void TextLayoutPrinter::printChunkOps(eld::Module &M, Fragment *F) const {
  auto Ops = LayoutInfo->getChunkOps().find(F);
  if (Ops == LayoutInfo->getChunkOps().end())
    return;
  getOutputStream() << " [Plugin : ";
  for (auto &Op : Ops->second) {
    std::string Annotation = Op->getAnnotation();
    if (!Annotation.empty())
      Annotation = ", Comment : " + Annotation;
    getOutputStream() << "{" << Op->getPluginOpStr() << ","
                      << Op->getPluginName() << Annotation << "}";
  }
  getOutputStream() << "]";
}

// Print fragment information for each section.
void TextLayoutPrinter::printOnlyLayoutFrag(eld::Module &CurModule,
                                            ELFSection *Section, Fragment *Frag,
                                            bool UseColor) {
  if (!Frag->getSize())
    return;
  DiagnosticEngine *DiagEngine = LinkConfig.getDiagEngine();
  if (Frag->getPaddingSize() > 0) {
    std::optional<uint64_t> PaddingValue =
        CurModule.getFragmentPaddingValue(Frag);
    printOnlyLayoutPadding(Section,
                           Frag->getOffset(DiagEngine) - Frag->getPaddingSize(),
                           Frag->getPaddingSize(),
                           PaddingValue ? *PaddingValue : 0, true, UseColor);
  }
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::YELLOW);

  auto FragmentInfoIter = LayoutInfo->getFragmentInfoMap().find(Frag);
  if (FragmentInfoIter == LayoutInfo->getFragmentInfoMap().end())
    return;
  LayoutFragmentInfo *FragmentInfo = FragmentInfoIter->second;
  printFragInfo(Frag, FragmentInfo, Section, CurModule);

  LayoutInfo->sortFragmentSymbols(FragmentInfo);

  for (auto *Sym : FragmentInfo->Symbols) {
    // Handle weak symbols.
    std::string ResolvedPath = getDecoratedPath(
        Sym->getResolveInfo()->getResolvedOrigin()->getInput());

    InputFile *ResolvedOrigin = Sym->getResolveInfo()->getResolvedOrigin();
    bool IsBitcode = false;

    if (ResolvedOrigin->isBitcode())
      IsBitcode = true;
    else if (getDecoratedPath(ResolvedOrigin->getInput()) !=
             FragmentInfo->getResolvedPath())
      continue;

    if (Sym->getNameData() == FragmentInfo->getName())
      continue;

    getOutputStream() << "\t"
                      << showDecoratedSymbolName(CurModule,
                                                 Sym->getResolveInfo());
    if (IsBitcode) {
      getOutputStream() << "\t"
                        << "#(Bitcode origin:"
                        << getDecoratedPath(ResolvedOrigin->getInput()) << ")";
    }
    getOutputStream() << "\n";
  }

  // Dump any information that can be used for debugging.
  Frag->dump(getOutputStream());

  if (UseColor)
    getOutputStream().resetColor();
}

/// FIXME: Lots of unnecessary code duplication with this function and
/// printOnlyLayoutFrag()
void TextLayoutPrinter::printFrag(eld::Module &CurModule, ELFSection *Section,
                                  Fragment *Frag, bool UseColor) {
  if (LayoutInfo->showOnlyLayout() || CurModule.isLinkStateBeforeLayout()) {
    printOnlyLayoutFrag(CurModule, Section, Frag, UseColor);
    return;
  }

  DiagnosticEngine *DiagEngine = LinkConfig.getDiagEngine();

  if (Frag->getPaddingSize() > 0) {
    std::optional<uint64_t> PaddingValue =
        CurModule.getFragmentPaddingValue(Frag);
    printPadding(Section, Frag->getOffset(DiagEngine) - Frag->getPaddingSize(),
                 Frag->getPaddingSize(), PaddingValue ? *PaddingValue : 0, true,
                 UseColor);
  }

  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::YELLOW);

  auto FragmentInfoIter = LayoutInfo->getFragmentInfoMap().find(Frag);
  if (FragmentInfoIter == LayoutInfo->getFragmentInfoMap().end())
    return;

  LayoutFragmentInfo *FragmentInfo = FragmentInfoIter->second;
  bool IsGc = Frag->getOwningSection()->isIgnore();
  printFragInfo(Frag, FragmentInfo, Section, CurModule);
  LayoutInfo->sortFragmentSymbols(FragmentInfo);

  const LayoutInfo::RemoveSymbolOpsMapT RemovedSymbols =
      LayoutInfo->getRemovedSymbols();

  const LayoutInfo::SetSymbolAddressOpsMapT SetSymbolAddressOps =
      LayoutInfo->getSetSymbolAddressOps();

  bool HasFragOffsets =
      (CurModule.getState() >= LinkState::ActBeforePerformingLayout);

  for (auto *Sym : FragmentInfo->Symbols) {
    // Handle weak symbols.
    std::string ResolvedPath = getDecoratedPath(
        Sym->getResolveInfo()->getResolvedOrigin()->getInput());

    InputFile *ResolvedOrigin = Sym->getResolveInfo()->getResolvedOrigin();
    bool IsBitcode = false;

    if (ResolvedOrigin->isBitcode())
      IsBitcode = true;
    else if (ResolvedOrigin->getInput()->decoratedPath(
                 LayoutInfo->showAbsolutePath()) !=
             FragmentInfo->getResolvedPath())
      continue;

    if (Sym->getNameData() == FragmentInfo->getName())
      continue;

    if (Sym->getNameData() == FragmentInfo->getRealName())
      continue;

    auto Removed = RemovedSymbols.find(Sym->getResolveInfo());

    auto SetAddress = SetSymbolAddressOps.find(Sym->getResolveInfo());

    if (!IsGc) {
      getOutputStream() << "\t";
      printOffsetHelper(HasFragOffsets, [&, this]() {
        getOutputStream() << "0x";
        getOutputStream().write_hex(
            LayoutInfo->calculateSymbolValue(Sym, CurModule));
        getOutputStream() << "\t";
      });
    } else {
      getOutputStream() << "#";
    }
    getOutputStream() << "\t"
                      << showDecoratedSymbolName(CurModule,
                                                 Sym->getResolveInfo());
    if (Removed != RemovedSymbols.end())
      getOutputStream() << " {" << Removed->getSecond()->getPluginOpStr()
                        << ", " << Removed->getSecond()->getPluginName() << "}";
    if (SetAddress != SetSymbolAddressOps.end())
      getOutputStream() << " {" << SetAddress->getSecond()->getPluginOpStr()
                        << ", " << SetAddress->getSecond()->getPluginName()
                        << "}";
    if (IsBitcode) {
      getOutputStream() << "\t"
                        << "#(Bitcode origin:"
                        << getDecoratedPath(ResolvedOrigin->getInput()) << ")";
    }
    getOutputStream() << "\n";
  }

  // Dump any information that can be used for debugging.
  Frag->dump(getOutputStream());

  if (UseColor)
    getOutputStream().resetColor();
}

// Write included Archive members in Map file.
void TextLayoutPrinter::printArchiveRecords(Module &Module, bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::CYAN);

  if (!LayoutInfo->getArchiveRecords().empty()) {
    getOutputStream() << "Archive member included because of file (symbol)\n";
    for (auto &Record : LayoutInfo->getArchiveRecordRange()) {
      auto Ret = LayoutInfo->getArchiveRecord(Record);
      getOutputStream() << Ret.first << "\n\t\t" << Ret.second << "\n";
    }
  }
  if (!Module.getArchiveLibraryList().size())
    return;
  getOutputStream()
      << "\nCount for Loaded archive member/Total archive members\n";
  for (auto *Item : Module.getArchiveLibraryList()) {
    ArchiveFile *File = llvm::dyn_cast_or_null<ArchiveFile>(Item);
    if (!File)
      continue;
    // FIXME: Here, we are ignoring MapDetail options show-absolute-path and
    // show-relative-path=...
    getOutputStream() << File->getInput()->decoratedPath() << " "
                      << File->getLoadedMemberCount() << "/"
                      << File->getTotalMemberCount() << "\n";
  }
  if (UseColor)
    getOutputStream().resetColor();
}

std::string
TextLayoutPrinter::showDecoratedSymbolName(eld::Module &CurModule,
                                           const ResolveInfo *R) const {
  return CurModule.getNamePool().getDecoratedName(
      R, LinkConfig.getOptions().shouldDemangle());
}

// If common symbols are present, write them in Map file
// along with size and resolved location.
void TextLayoutPrinter::printCommons(eld::Module &CurModule, bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::MAGENTA);

  auto CommonSyms = LayoutInfo->getAllocatedCommonSymbols(CurModule);

  if (CommonSyms.empty())
    return;

  getOutputStream()
      << "\nAllocating common symbols\nCommon symbol\tsize\tfile\n\n";

  for (auto *Sym : CommonSyms) {
    getOutputStream() << showDecoratedSymbolName(CurModule, Sym) << "\t0x";
    getOutputStream().write_hex(Sym->getSize());
    InputFile *Input = Sym->getResolvedOrigin();
    if (Input)
      getOutputStream() << "\t" << getDecoratedPath(Input->getInput());
    getOutputStream() << "\n";
  }
  if (UseColor)
    getOutputStream().resetColor();
}

// If exclude list is present, add it to map file along with the symbol list.
void TextLayoutPrinter::printExternList(Module &CurModule, bool UseColor) {
  if (!CurModule.getScript().hasExternCommand())
    return;
  const std::vector<ScriptCommand *> &ScriptCommands =
      CurModule.getScript().getScriptCommands();
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::MAGENTA);
  getOutputStream() << "\nExtern list files\n";
  std::string CurrFile = "";
  std::function<std::string(const Input *)> GetDecoratedPath =
      [=](const Input *I) { return this->getDecoratedPath(I); };
  for (ScriptCommand *Cmd : ScriptCommands) {
    if (!Cmd->isExtern())
      continue;
    if (CurrFile != Cmd->getContext()) {
      CurrFile = Cmd->getContext();
      getOutputStream() << CurrFile << "\n";
    }
    for (const SymbolContainer *SymContainer :
         llvm::cast<ExternCmd>(Cmd)->getSymbolContainers()) {
      getOutputStream() << "Pattern: "
                        << SymContainer->getDecoratedWildcardPattern() << "\n";

      SymContainer->dump(getOutputStream(), GetDecoratedPath);
    }
  }
  if (UseColor)
    getOutputStream().resetColor();
}

// If dynamic list is present, add it to map file along with the symbol list.
void TextLayoutPrinter::printDynamicList(Module &CurModule, bool UseColor) {
  const llvm::DenseMap<InputFile *, Module::ScriptSymbolList>
      &DynamicListFileToScriptSymbolsMap =
          CurModule.getDynamicListFileToScriptSymbolsMap();
  if (!DynamicListFileToScriptSymbolsMap.size())
    return;
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::MAGENTA);
  getOutputStream() << "\nDynamic list files\n";
  std::function<std::string(const Input *)> GetDecoratedPath =
      [=](const Input *I) { return this->getDecoratedPath(I); };
  for (auto Item : DynamicListFileToScriptSymbolsMap) {
    if (!Item.second.size())
      continue;
    getOutputStream() << GetDecoratedPath(Item.first->getInput());
    for (const ScriptSymbol *Sym : Item.second) {
      getOutputStream()
          << "\nPattern: "
          << Sym->getSymbolContainer()->getWildcardPatternAsString() << "\n";
      Sym->getSymbolContainer()->dump(getOutputStream(), GetDecoratedPath);
    }
  }
  if (UseColor)
    getOutputStream().resetColor();
}

// If version list is present, add it to map file along with the symbol list.
void TextLayoutPrinter::printVersionList(Module &CurModule, bool UseColor) {
  const auto &VersionScripts = CurModule.getVersionScripts();
  const auto &LinkerScriptVersionScripts =
      CurModule.getLinkerScriptVersionScripts();
  if (VersionScripts.empty() && LinkerScriptVersionScripts.empty())
    return;
  getOutputStream() << "\nVersion Script Information\n";
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::MAGENTA);
  std::function<std::string(const Input *)> GetDecoratedPath =
      [=](const Input *I) { return this->getDecoratedPath(I); };
  for (const auto *Item : VersionScripts)
    Item->dump(getOutputStream(), GetDecoratedPath);
  for (const auto *Item : LinkerScriptVersionScripts)
    Item->dump(getOutputStream(), GetDecoratedPath);
  if (UseColor)
    getOutputStream().resetColor();
}

// Write the Linker scripts used to the Map file.
void TextLayoutPrinter::printScriptIncludes(bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  if (LayoutInfo->getLinkerScripts().size())
    getOutputStream() << "\nLinker scripts used (including INCLUDE command)\n";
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
    getOutputStream() << Indent << LinkerScriptName;
    getOutputStream() << "\n";
  }
  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printLinkerScriptHash(eld::Module &Module,
                                              bool UseColor) {
  if (!Module.getScript().isHashingEnabled())
    return;
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  getOutputStream() << "\nLinker script hash: " << Module.getScript().getHash()
                    << "\n";
  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printVersionScripts(bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);
  if (LayoutInfo->getVersionScripts().size())
    getOutputStream() << "\nVersion scripts used\n";
  for (auto &Script : LayoutInfo->getVersionScriptRange()) {
    std::string VersionScriptName = Script;
    if (LinkConfig.getOptions().hasMappingFile())
      VersionScriptName = LayoutInfo->getPath(VersionScriptName) + "(" +
                          VersionScriptName + ")";
    getOutputStream() << VersionScriptName;
    getOutputStream() << "\n";
  }
  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printLinkerInsertedTimingStats(Module &CurModule) {
  TimingFragment *F = CurModule.getBackend().getTimingFragment();
  const TimingSlice *T = F->getTimingSlice();
  getOutputStream() << T->getModuleName() << " " << T->getDate() << " "
                    << T->getDurationSeconds() << "\n";
}

void TextLayoutPrinter::printBuildStatistics(Module &CurModule, bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::MAGENTA);
  getOutputStream() << "\nBuild Statistics";
  getOutputStream() << "\n# <file> <start time> <duration>\n";
  for (auto &I : LayoutInfo->getInputActionRange()) {
    if (I.Inp == nullptr || I.Inp->getInputFile() == nullptr)
      continue;
    if (!I.Inp->getInputFile()->isObjectFile())
      continue;
    ELFObjectFile *EObj = llvm::dyn_cast<ELFObjectFile>(I.Inp->getInputFile());
    if (EObj->getTimingSection()) {
      for (const Fragment *TF : EObj->getTimingSection()->getFragmentList()) {
        const TimingSlice *TimingSection =
            llvm::dyn_cast<TimingFragment>(TF)->getTimingSlice();
        getOutputStream() << TimingSection->getModuleName() << " "
                          << TimingSection->getDate() << " "
                          << TimingSection->getDurationSeconds() << "\n";
      }
    }
  }
  if (LinkConfig.getOptions().getInsertTimingStats()) {
    printLinkerInsertedTimingStats(CurModule);
  }
  getOutputStream() << "\n";
  getOutputStream().resetColor();
}

// Print the loaded Linker scripts and Memory Map files.
void TextLayoutPrinter::printInputActions(bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::BLUE);
  getOutputStream() << "\nLinker Script and memory map\n";
  for (auto &I : LayoutInfo->getInputActionRange())
    getOutputStream() << LayoutInfo->getStringFromLoadSequence(I) << "\n";
  if (UseColor)
    getOutputStream().resetColor();
}

std::string TextLayoutPrinter::commandLineWithMappings() {
  std::string Original = "";
  for (const auto *Arg : LinkConfig.getOptions().getArgs())
    if (Arg) {
      Original.append(LinkConfig.getFileFromHash(std::string(Arg)));
      Original.append(" ");
    }
  return Original;
}

// Print Map file header information like Linker architecture, version, etc.
void TextLayoutPrinter::printArchAndVersion(bool UseColor, Module const &M) {
  if (!eld::getVendorName().empty())
    getOutputStream() << "# Linker from " << eld::getVendorName() << " Version "
                      << eld::getVendorVersion() << "\n";
  getOutputStream() << "# Linker based on LLVM version: "
                    << eld::getELDVersion() << "\n";
  getOutputStream() << "# Linker: " << getELDRevision() << "\n";
  getOutputStream() << "# LLVM: " << getLLVMRevision() << "\n";
  LinkConfig.printOptions(getOutputStream(), M, UseColor);

  // Print the command line in the Map file.
  std::string CommandLine;
  std::string Separator = "";
  for (const auto *Arg : LinkConfig.getOptions().getArgs()) {
    CommandLine.append(Separator);
    Separator = " ";
    if (Arg)
      CommandLine.append(std::string(Arg));
  }
  getOutputStream() << "# CommandLine : " << CommandLine;
  getOutputStream() << "\n";
  if (LinkConfig.getOptions().hasMappingFile()) {
    getOutputStream() << "# Original CommandLine : "
                      << commandLineWithMappings();
    getOutputStream() << "\n";
  }
}

void TextLayoutPrinter::printMemoryCommand(const MemoryCmd &Command) {
  std::string Str;
  {
    llvm::raw_string_ostream OS(Str);
    Command.dumpOnlyThis(OS);
    getOutputStream() << "# " << OS.str();
    getOutputStream() << "\n";
    getOutputStream() << "#{";
    getOutputStream() << "\n";
  }
  for (const auto *MemSpec : Command.getMemoryDescriptors()) {
    llvm::raw_string_ostream OS(Str);
    Str.clear();
    MemSpec->dump(OS);
    getOutputStream() << "#"
                      << "\t" << OS.str();
  }
  getOutputStream() << "#}";
  getOutputStream() << "\n";
}

void TextLayoutPrinter::printPhdrsCommand(const PhdrsCmd &Command) {
  std::string Str;
  {
    llvm::raw_string_ostream OS(Str);
    Command.dumpOnlyThis(OS);
    getOutputStream() << "# " << OS.str();
    getOutputStream() << "\n";
    getOutputStream() << "#{";
    getOutputStream() << "\n";
  }
  for (const auto *Cmd : Command.getPhdrDescriptors()) {
    if (!Cmd || !Cmd->isPhdrDesc())
      continue;
    llvm::raw_string_ostream OS(Str);
    Str.clear();
    Cmd->dump(OS);
    getOutputStream() << "#"
                      << "\t" << OS.str();
  }
  getOutputStream() << "#}";
  getOutputStream() << "\n";
}

void TextLayoutPrinter::printScriptCommands(const LinkerScript &Script) {
  for (const auto *Cmd : Script.getScriptCommands()) {
    if (const auto *Phdrs = llvm::dyn_cast<PhdrsCmd>(Cmd))
      printPhdrsCommand(*Phdrs);
    else if (const auto *Memory = llvm::dyn_cast<MemoryCmd>(Cmd))
      printMemoryCommand(*Memory);
  }

  for (const OverlayDesc *O : Script.getOverlayDescs()) {
    std::string Str;
    llvm::raw_string_ostream OS(Str);
    O->dump(OS);
    OS.flush();

    llvm::SmallVector<llvm::StringRef, 16> Lines;
    llvm::StringRef(Str).split(Lines, '\n', /*MaxSplit=*/-1,
                               /*KeepEmpty=*/false);
    for (llvm::StringRef L : Lines)
      getOutputStream() << "# " << L << "\n";
  }
}

void TextLayoutPrinter::printAssignment(const Assignment &A, Module &M,
                                        bool UseColor) {
  if (!LayoutInfo->showOnlyLayout()) {
    bool WithValues = !M.isLinkStateBeforeLayout();
    A.dumpMap(getOutputStream(), UseColor, /*EndWithNewLine=*/false,
              WithValues);
    // Show the actual expression as present in the linker script
    getOutputStream() << " # ";
  }
  A.dumpMap(getOutputStream(), UseColor, /*EndWithNewLine=*/true,
            /*WithValues=*/false,
            /*AddIndent=*/LayoutInfo->showOnlyLayout());
}

// Start adding mapping information to map file
// starting with Map file Header information, e.g. Architechture, Version,
// etc. If use of color for text is enabled, print text with a foreground
// color. Reset the colors to terminal defaults after writing.
void TextLayoutPrinter::printMapFile(eld::Module &Module) {
  LayoutInfo->buildMergedMaps(Module);
  GNULDBackend &Backend = Module.getBackend();
  bool UseColor = LinkConfig.getOptions().getColor() &&
                  LinkConfig.getOptions().getColorMap();
  LinkerScript const &Script = Module.getScript();

  printArchAndVersion(UseColor, Module);
  printStats(LayoutInfo->getLinkStats(), Module);
  printIsFileHeaderLoadedInfo(Backend.isFileHeaderLoaded(), UseColor);
  printIsPHDRSLoadedInfo(Backend.isPHDRSLoaded(), UseColor);
  // Print image start address.
  if (Backend.hasImageStartVMA()) {
    getOutputStream() << "# Image start address: "
                      << "~ 0x";
    getOutputStream().write_hex(Backend.getImageStartVMA());
    getOutputStream() << "\n";
  }

  if (LayoutInfo->showRelativePath())
    getOutputStream() << "# Basepath: " << LayoutInfo->getBasepath().value()
                      << "\n";

  printArchiveRecords(Module, UseColor);
  printExternList(Module, UseColor);
  printDynamicList(Module, UseColor);
  printVersionList(Module, UseColor);
  printCommons(Module, UseColor);
  printInputActions(UseColor);
  printBuildStatistics(Module, UseColor);
  printScriptIncludes(UseColor);
  printVersionScripts(UseColor);
  printLinkerScriptHash(Module, UseColor);
  printGlobalPluginInfo(Module, UseColor);

  if (Backend.getEntrySymbol())
    getOutputStream() << "\n"
                      << "Entry point: "
                      << Backend.getEntrySymbol()->getNameData() << "\n";

  getOutputStream() << "\n";
  getOutputStream() << "# Output Section and Layout "
                    << "\n";

  printScriptCommands(Script);

  for (const auto *X : (Script.getScriptCommands())) {
    if (const Assignment *A = llvm::dyn_cast<Assignment>(X))
      if (A->getLevel() == Assignment::Level::BeforeSections)
        printAssignment(*A, Module, UseColor);
  }

  printLayout(Module);

  if (!LayoutInfo->showOnlyLayout())
    printPluginInfo(Module);
}

void TextLayoutPrinter::printLayout(eld::Module &Module) {
  // Get start and end points from section map to iterate over each section.
  LinkerScript const &Script = Module.getScript();
  GNULDBackend &Backend = Module.getBackend();
  bool UseColor = LinkConfig.getOptions().getColor() &&
                  LinkConfig.getOptions().getColorMap();

  bool LinkerScriptHasSectionsCommand =
      Module.getScript().getLinkerScriptHasSectionsCommand();

  auto Sections = Script.getSectionMap().getOutputSections();
  if (Module.isLinkStateBeforeLayout())
    getOutputStream() << "Initial layout:\n";
  for (auto Out = Sections.begin(), OutEnd = Sections.end(); Out != OutEnd;
       ++Out) {

    ELFSection *Cur = (*Out)->getSection();
    if ((LayoutInfo->showHeaderDetails() &&
         (Cur->getName() == "__ehdr__" || Cur->getName() == "__pHdr__")) ||
        (!Cur->isNullType() &&
         (LinkerScriptHasSectionsCommand || Cur->isWanted() || Cur->getSize() ||
          (*Out)->size())) ||
        (Module.isLinkStateBeforeLayout() && !(*Out)->getName().empty()))
      printSection(Backend, *Out, UseColor);

    // print padding from output section start to first frag
    for (const GNULDBackend::PaddingT &P : Backend.getPaddingBetweenFragments(
             Cur, nullptr, (*Out)->getFirstFrag())) {

      printPadding(Cur, P.StartOffset, P.EndOffset - P.StartOffset,
                   P.Exp ? P.Exp->resultOrZero() : 0, false, UseColor);
    }
    for (OutputSectionEntry::iterator In = (*Out)->begin(),
                                      InEnd = (*Out)->end();
         In != InEnd; ++In) {
      ELFSection *IS = (*In)->getSection();
      // Evaluate all assignments at the beginning of input section.
      for (auto *Assign : (*In)->getSymbolAssignmentsRange()) {
        printAssignment(*Assign, Module, UseColor);
      }
      if ((*In)->getInputDesc()) {
        (*In)->getInputDesc()->dumpMap(getOutputStream(), UseColor, false);
        if (!LayoutInfo->dontShowTiming() &&
            !llvm::isa<OutputSectData>((*In)->getInputDesc()))
          (*In)->dumpMap(getOutputStream());
        getOutputStream() << "\n";
      }

      // Print garbage collected sections.
      // We do not print garbage-collected sections in BeforeLayout state
      // because in before layout state garbage-collection may or may not
      // have happened and we are printing all the sections(fragments) later on
      // anyways. If we print ignored sections here too, then we will be
      // printing many sections two times.
      if (!Module.isLinkStateBeforeLayout()) {
        for (auto *S : (*In)->getMatchedInputSections()) {
          if (!S->isIgnore())
            continue;
          for (auto *F : S->getFragmentList())
            printFrag(Module, Cur, F, UseColor);
        }
      }
      if ((!IS || !IS->hasFragments()) && !Module.isLinkStateBeforeLayout())
        continue;
      // Do not print fragments of OutputSectData commands.
      // Fragments and sections of OutputSectData is an internal
      // implementation and may confuse the users.
      if ((*In)->getInputDesc() &&
          llvm::isa<OutputSectData>((*In)->getInputDesc()))
        continue;
      printFragments(Module, *Cur, **In, UseColor);
      // print padding between current rule and next rule with content
      const RuleContainer *NextRuleWithContent =
          (*In)->getNextRuleWithContent();

      if ((*In)->hasContent()) {
        for (const GNULDBackend::PaddingT &P :
             Backend.getPaddingBetweenFragments(
                 Cur, (*In)->getLastFrag(),
                 NextRuleWithContent ? NextRuleWithContent->getFirstFrag()
                                     : nullptr)) {

          printPadding(Cur, P.StartOffset, P.EndOffset - P.StartOffset,
                       P.Exp ? P.Exp->resultOrZero() : 0, false, UseColor);
        }
      }
    }

    (*Out)->forEachPostOutputSectionAssignment(
        [&](const Assignment *A) { printAssignment(*A, Module, UseColor); });
  }
}

void TextLayoutPrinter::flush() {
  if (Buffer) {
    (*LayoutFile) << Buffer->str();
    Buffer->str().clear();
    (*LayoutFile).flush();
  }
}

TextLayoutPrinter::~TextLayoutPrinter() {
  flush();
}

void TextLayoutPrinter::clearInputRecords() {
  LayoutInfo->resetArchiveRecords();
  LayoutInfo->resetInputActions();
}

void TextLayoutPrinter::printIsFileHeaderLoadedInfo(bool IsLoaded,
                                                    bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);

  getOutputStream() << "# Is file header loaded: "
                    << (IsLoaded ? "true" : "false") << "\n";

  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printIsPHDRSLoadedInfo(bool IsLoaded, bool UseColor) {
  if (UseColor)
    getOutputStream().changeColor(llvm::raw_ostream::GREEN);

  getOutputStream() << "# Is PHDRS loaded: " << (IsLoaded ? "true" : "false")
                    << "\n";

  if (UseColor)
    getOutputStream().resetColor();
}

void TextLayoutPrinter::printTotalSymbolStats(const Module &Module) {
  const ObjectLinker::SymbolStats &SymStats =
      Module.getLinker()->getObjectLinker()->getTotalSymbolStats();
  getOutputStream() << "# Total Symbols: "
                    << SymStats.Global + SymStats.Local + SymStats.Weak +
                           SymStats.Absolute - SymStats.File
                    << " "
                    << "{ "
                    << "Global: " << SymStats.Global << ", "
                    << "Local: " << SymStats.Local << ", "
                    << "Weak: " << SymStats.Weak << ", "
                    << "Absolute: " << SymStats.Absolute << ", "
                    << "Hidden: " << SymStats.Hidden << ", "
                    << "Protected: " << SymStats.ProtectedSyms << " "
                    << "}\n";
}

void TextLayoutPrinter::printDiscardedSymbolStats(const Module &Module) {
  const ObjectLinker::SymbolStats &SymStats =
      Module.getLinker()->getObjectLinker()->getDiscardedSymbolStats();
  getOutputStream() << "# Discarded Symbols: "
                    << SymStats.Global + SymStats.Local + SymStats.Weak +
                           SymStats.Absolute - SymStats.File
                    << " "
                    << "{ "
                    << "Global: " << SymStats.Global << ", "
                    << "Local: " << SymStats.Local << ", "
                    << "Weak: " << SymStats.Weak << ", "
                    << "Absolute: " << SymStats.Absolute << ", "
                    << "Hidden: " << SymStats.Hidden << ", "
                    << "Protected: " << SymStats.ProtectedSyms << " "
                    << "}\n";
}

std::string TextLayoutPrinter::getDecoratedPath(const Input *I) const {
  std::optional<std::string> Basepath = LayoutInfo->getBasepath();
  if (Basepath.has_value())
    return I->getDecoratedRelativePath(Basepath.value());
  return I->decoratedPath(LayoutInfo->showAbsolutePath());
}

void TextLayoutPrinter::printFragments(Module &Module, ELFSection &OutSect,
                                       RuleContainer &R, bool UseColor) {
  if (Module.isLinkStateBeforeLayout()) {
    for (auto *S : R.getMatchedInputSections()) {
      for (auto *F : S->getFragmentList())
        printFrag(Module, &OutSect, F, UseColor);
    }
  } else {
    for (auto &F : R.getSection()->getFragmentList())
      printFrag(Module, &OutSect, F, UseColor);
  }
}

void TextLayoutPrinter::printOffsetHelper(bool HasOffset,
                                          std::function<void()> F) const {
  if (!HasOffset) {
    getOutputStream() << "NA";
    return;
  }
  F();
}
