//===- GarbageCollection.cpp-----------------------------------------------===//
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

#include "eld/GarbageCollection/GarbageCollection.h"
#include "eld/Config/Config.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Input/BitcodeFile.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/StrToken.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/Support/Casting.h"
#include <queue>
#include <stdlib.h>
#include <string.h>
#include <vector>

using namespace eld;
using namespace llvm;

//===----------------------------------------------------------------------===//
// Non-member functions
//===----------------------------------------------------------------------===//
namespace {
static inline Section *getInputSectionForSymbol(ResolveInfo &SymbolInfo) {
  if (SymbolInfo.isBitCode())
    return llvm::dyn_cast<eld::BitcodeFile>(SymbolInfo.getResolvedOrigin())
        ->getInputSectionForSymbol(SymbolInfo);
  if (SymbolInfo.getOutputSymbol() &&
      SymbolInfo.getOutputSymbol()->hasFragRef())
    return SymbolInfo.getOwningSection();
  return nullptr;
}
} // namespace

/// shouldProcessGC - check if the section kind is handled in GC
bool GarbageCollection::mayProcessGC(ELFSection &CurSection) {
  bool Ret = false;
  if (CurSection.isExcludedFromGC())
    return false;
  std::optional<bool> BackendShouldProcess =
      Backend.shouldProcessSectionForGC(CurSection);
  if (BackendShouldProcess)
    return *BackendShouldProcess;
  switch (CurSection.getKind()) {
  case LinkerSectionKind::Ignore:
    Ret = false;
    break;
  // take nullptr and StackNote directly
  case LinkerSectionKind::Null:
  case LinkerSectionKind::StackNote:
    Ret = false;
    break;
  case LinkerSectionKind::Relocation:
    Ret = false;
    break;
  // Make these flags go along with whatever is part of the root set.
  case LinkerSectionKind::EhFrame:
  case LinkerSectionKind::SFrame:
    Ret = false;
    break;
  case LinkerSectionKind::Regular:
  case LinkerSectionKind::Common:
  case LinkerSectionKind::Internal:
  case LinkerSectionKind::Target:
  case LinkerSectionKind::MetaData:
  case LinkerSectionKind::GCCExceptTable:
    Ret = true;
    break;
  case LinkerSectionKind::MergeStr:
    if (CurSection.isAlloc())
      return true;
    LLVM_FALLTHROUGH;
  case LinkerSectionKind::Note:
  case LinkerSectionKind::Debug:
  case LinkerSectionKind::Discard:
  case LinkerSectionKind::NamePool:
  case LinkerSectionKind::EhFrameHdr:
  case LinkerSectionKind::Group:
  case LinkerSectionKind::Version:
  case LinkerSectionKind::OutputSectData:
  default:
    Ret = false;
    break;
  } // end of switch
  return Ret;
}

//===----------------------------------------------------------------------===//
// GarbageCollection::SectionReachedListMap
//===----------------------------------------------------------------------===//
void GarbageCollection::SectionReachedListMap::addReference(
    Section &Source, Section &Destination) {
  getReachedList(Source).insert(&Destination);
}

GarbageCollection::SectionListTy &
GarbageCollection::SectionReachedListMap::getReachedList(Section &Source) {
  return ReachedSections[&Source];
}

GarbageCollection::SectionListTy *
GarbageCollection::SectionReachedListMap::findReachedList(Section &Source) {
  auto It = ReachedSections.find(&Source);
  if (It == ReachedSections.end())
    return nullptr;
  return &It->second;
}

GarbageCollection::SymbolListTy &
GarbageCollection::SectionReachedListMap::getReachedSymbolList(
    Section &Source) {
  return ReachedSymbols[&Source];
}

GarbageCollection::SymbolListTy *
GarbageCollection::SectionReachedListMap::findReachedSymbolList(
    Section &Source) {
  auto It = ReachedSymbols.find(&Source);
  if (It == ReachedSymbols.end())
    return nullptr;
  return &It->second;
}

void GarbageCollection::SectionReachedListMap::
    findReachedBitCodeSectionsAndSymbols(Module &LinkModule) {

  while (!PendingBitcodeSections.empty()) {
    Section *InputSection = PendingBitcodeSections.front();
    PendingBitcodeSections.pop();
    if (findReachedList(*InputSection))
      continue;
    // If the bitcode section has already been traversed, just continue;
    SectionListTy &ReachedSects = getReachedList(*InputSection);
    SymbolListTy &ReachedSyms = getReachedSymbolList(*InputSection);

    auto ProcessSym = [&](ResolveInfo *SymInfo) {
      InputFile *Input = SymInfo->getResolvedOrigin();
      if (!Input->isBitcode()) {
        if (SymInfo->getOutputSymbol()->hasFragRef()) {
          ReachedSects.insert(SymInfo->getOwningSection());
          ReachedSyms.insert(SymInfo->getOutputSymbol());
        }
      } else {
        BitcodeFile *BitcodeFile = llvm::dyn_cast<eld::BitcodeFile>(Input);
        if (Section *SectionForSymbol =
                BitcodeFile->getInputSectionForSymbol(*SymInfo)) {
          ReachedSects.insert(SectionForSymbol);
          // If the bitcode section has already been traversed, just
          // continue;
          if (!findReachedList(*SectionForSymbol))
            enqueueBitcodeSection(SectionForSymbol);
        }
      }
    };

    auto RefIt = LinkModule.getBitcodeReferencedSymbols().find(InputSection);
    if (RefIt == LinkModule.getBitcodeReferencedSymbols().end())
      continue;

    for (const auto &S : RefIt->second) {
      LDSymbol *Sym = S->getOutputSymbol();
      // check if this sym is defined in linker script
      if (Sym->getResolveInfo()->getOutputSymbol() &&
          Sym->getResolveInfo()->getOutputSymbol()->getScriptDefined()) {
        if (const Assignment *Assignment =
                LinkModule.getAssignmentForSymbol(Sym->getNameData())) {
          std::vector<ResolveInfo *> SymbolsForAssignment;
          Assignment->getSymbols(SymbolsForAssignment);
          for (auto &SymInfo : SymbolsForAssignment)
            ProcessSym(SymInfo);
        }
      } else
        ProcessSym(Sym->getResolveInfo());
    }
  }
}

//===----------------------------------------------------------------------===//
// GarbageCollection
//===----------------------------------------------------------------------===//
GarbageCollection::GarbageCollection(LinkerConfig &LinkConfig,
                                     const GNULDBackend &TargetBackend,
                                     Module &LinkModule)
    : Config(LinkConfig), Backend(TargetBackend), LinkModule(LinkModule) {}

GarbageCollection::~GarbageCollection() = default;

bool GarbageCollection::run(const std::string &Phase, bool CommonSectionsOnly) {
  // 1. traverse all the relocations to set up the reached sections of each
  // section
  {
    eld::RegisterTimer T("Get Reachable Sections", "Garbage Collection",
                         Config.getOptions().printTimingStats());

    setUpReachedSectionsAndSymbols();
    Backend.setUpReachedSectionsForGC(Reachability);
  }

  SectionSetTy Entry;
  SectionSetTy LiveSet;
  {
    eld::RegisterTimer T("Compute Entry Sections", "Garbage Collection",
                         Config.getOptions().printTimingStats());
    // 2. get all sections defined the entry point
    if (!getEntrySections(Entry))
      return false;
  }

  {
    eld::RegisterTimer T("Find Dead Code", "Garbage Collection",
                         Config.getOptions().printTimingStats());
    // 3. find all the referenced sections those can be reached by entry
    if (LinkModule.getPrinter()->traceGCLive())
      Config.raise(Diag::tracing_gc_phase) << Phase;
    findReferencedSectionsAndSymbols(Entry, LiveSet);
  }

  // 4. stripSections - set the unreached sections to Ignore
  {
    eld::RegisterTimer T("Apply Dead Code Elimination", "Garbage Collection",
                         Config.getOptions().printTimingStats());
    stripSections(LiveSet, CommonSectionsOnly);
  }
  return true;
}

void GarbageCollection::setUpReachedSectionsAndSymbols() {
  // traverse all the input relocations to setup the reached sections
  Module::obj_iterator Input, InEnd = LinkModule.objEnd();
  llvm::raw_ostream *stream = nullptr;
  llvm::DenseMap<uint64_t,
                 llvm::DenseSet<std::pair<ELFSection *, ResolveInfo *>>>
      crefMap;
  LinkerScript::Assignments::iterator Symit, Symite;
  Symite = LinkModule.getScript().getAssignments().end();
  Symit = LinkModule.getScript().getAssignments().begin();
  for (; Symit != Symite; Symit++) {
    ResolveInfo *Info =
        LinkModule.getNamePool().findInfo((*Symit)->getName().str());
    if (Info != nullptr && Info->getOutputSymbol() != nullptr &&
        (*Symit)->getType() == Assignment::DEFAULT)
      Info->getOutputSymbol()->setScriptDefined();
  }

  size_t column = 54;
  size_t SpaceBwField = 4;
  if (LinkModule.getPrinter()->traceGC()) {
    stream = &(llvm::outs());
    Config.raise(Diag::trace_gc_header)
        << std::string(column - strlen("Referring site"), ' ');
  }
  for (Input = LinkModule.objBegin(); Input != InEnd; ++Input) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*Input);
    if (!ObjFile)
      continue;
    for (auto &RelocSect : ObjFile->getRelocationSections()) {
      // bypass the discarded relocation section
      // 1. its section kind is changed to Ignore. (The target section is a
      // discarded group section.)
      // 2. it has no reloc data. (All symbols in the input relocs are in the
      // discarded group sections)
      auto *ApplySect =
          llvm::dyn_cast_or_null<ELFSection>(RelocSect->getLink());
      if (RelocSect->isIgnore())
        continue;
      if (RelocSect->isDiscard())
        continue;

      std::string name;
      bool FirstField = true;

      if (LinkModule.getPrinter()->traceGC() && ApplySect &&
          mayProcessGC(*ApplySect)) {
        name = ApplySect->getDecoratedName(Config.getOptions());
        if (name.size() > (column - SpaceBwField))
          name = llvm::StringRef(name)
                     .drop_back(name.size() - (column - SpaceBwField))
                     .str();
        *stream << "\n" << name;
      }

      // Reached symbols from section.
      SymbolListTy *ReachedSyms =
          &Reachability.getReachedSymbolList(*ApplySect);
      // Reached sections from section.
      SectionListTy *ReachedSects = &Reachability.getReachedList(*ApplySect);

      for (auto &Reloc : ApplySect->getRelocations()) {
        auto RecordOneRef = [&](Relocation *Reloc) -> void {
          ResolveInfo *Sym = Reloc->getSymInfo();

          // only the target symbols defined in the input fragments can make the
          // reference
          if (nullptr == Sym)
            return;

          if (Sym->isBitCode()) {
            InputFile *Input = Sym->getResolvedOrigin();
            Section *Bs = llvm::dyn_cast<eld::BitcodeFile>(Input)
                              ->getInputSectionForSymbol(*Sym);
            if (!Bs)
              return;
            ReachedSyms->insert(Sym->getOutputSymbol());

            ReachedSects->insert(Bs);

            Reachability.enqueueBitcodeSection(Bs);
            return;
          }
          // If symbol is script defined, traverse over the symbols that is
          // referenced by the expression and make them live, if this symbol is
          // live.
          if (!Sym->isDefine() ||
              (!Sym->getOutputSymbol()->getScriptDefined() &&
               !Sym->getOutputSymbol()->hasFragRef())) {
            if (Sym->isCommon() || Sym->getOutputSymbol()) {
              std::pair<SymbolListTy::iterator, bool> Result =
                  ReachedSyms->insert(Sym->getOutputSymbol());

              // For section magic symbol, we mark every section seen before
              // it refers as reached
              llvm::StringRef SymName(Sym->getOutputSymbol()->getNameData());
              llvm::StringRef SectName;
              if (SymName.starts_with("__start_")) {
                SectName = SymName.drop_front(8);
              } else if (SymName.starts_with("__stop_")) {
                SectName = SymName.drop_front(7);
              }
              if (SectName.size() > 0) {
                // We need keep this section.
                for (auto &O : LinkModule.getObjectList()) {
                  ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(O);
                  if (!ObjFile)
                    continue;
                  for (auto &Sect : ObjFile->getSections()) {
                    ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
                    if (Section->getName() == SectName)
                      ReachedSects->insert(Section);
                  }
                }
              }

              ELFSection *TargetSec = nullptr;
              if (Sym->getOutputSymbol()->hasFragRef()) {
                TargetSec = Sym->getOwningSection();
                ReachedSects->insert(TargetSec);
              }

              if (Result.second && LinkModule.getPrinter()->traceGC() &&
                  ApplySect && mayProcessGC(*ApplySect)) {
                if (FirstField)
                  stream->indent(column - name.size());
                else
                  stream->indent(column);
                *stream << LinkModule.getNamePool().getDecoratedName(
                               Sym, Config.getOptions().shouldDemangle())
                        << " (Symbol)\n";
                FirstField = false;
              }
              if ((Config.getOptions().getGCCref() == Sym->getNameData()) &&
                  mayProcessGC(*ApplySect)) {
                crefMap[Sym->getOutputSymbol()->getSectionIndex()].insert(
                    std::make_pair(ApplySect, Sym));
              }
            }
            return;
          }

          // only the target symbols defined in the concerned sections can make
          // the reference
          ELFSection *TargetSect = nullptr;

          // check if this sym is defined in linker script
          if (Sym->getOutputSymbol()->getScriptDefined()) {
            std::vector<ResolveInfo *> SymbolsForAssignment;
            const Assignment *Assignment =
                LinkModule.getAssignmentForSymbol(Sym->getNameData());
            if (Assignment) {
              Assignment->getSymbols(SymbolsForAssignment);
              for (auto &S : SymbolsForAssignment) {
                if (S->getOutputSymbol()) {
                  if (S->getOutputSymbol()->hasFragRef()) {
                    ReachedSects->insert(S->getOwningSection());
                    ReachedSyms->insert(S->getOutputSymbol());
                  }
                }
              }
            }
            return;
          }

          TargetSect = Sym->getOwningSection();

          ReachedSects->insert(TargetSect);
          ReachedSyms->insert(Sym->getOutputSymbol());

          if (LinkModule.getPrinter()->traceGC() && ApplySect &&
              mayProcessGC(*ApplySect)) {
            if (FirstField)
              stream->indent(column - name.size());
            else
              stream->indent(column);
            *stream << TargetSect->getDecoratedName(Config.getOptions())
                    << " (section) \n";
            FirstField = false;
          }
          if ((Config.getOptions().getGCCref() == TargetSect->getName()) &&
              mayProcessGC(*ApplySect)) {
            crefMap[TargetSect->getIndex()].insert(
                std::make_pair(ApplySect, Sym));
          }
        };
        RecordOneRef(Reloc);
      }
    }
  }
  Reachability.findReachedBitCodeSectionsAndSymbols(LinkModule);
  if (!Config.getOptions().getGCCref().empty()) {
    for (auto &I : crefMap) {
      Config.raise(Diag::symbols_referring)
          << Config.getOptions().getGCCref() << I.first;
      for (auto &J : I.second)
        Config.raise(Diag::referred_symbol)
            << LinkModule.getNamePool().getDecoratedName(
                   J.second, Config.getOptions().shouldDemangle())
            << J.first->getDecoratedName(Config.getOptions())
            << J.first->getIndex();
    }
  }
}

bool GarbageCollection::getEntrySections(SectionSetTy &EntrySections) {
  // all the KEEP sections defined in ldscript are entries, traverse all the
  // input sections and check the SectionMap to find the KEEP sections
  bool HasEntrySymbol = false;
  ELFSection *FirstTextSect = nullptr;
  LDSymbol *EntrySym =
      LinkModule.getNamePool().findSymbol(Backend.getEntry().str());
  if ((EntrySym != nullptr) && (EntrySym->hasFragRef())) {
    EntrySections.insert(
        EntrySym->getFragRef()->getFragment()->getOwningSection());
    HasEntrySymbol = true;
  } else {
    ResolveInfo *EntryInfo =
        LinkModule.getNamePool().findInfo(Backend.getEntry().str());
    if (EntryInfo && EntryInfo->isBitCode()) {
      EntryInfo->shouldPreserve(true);
      Section *Sect = getInputSectionForSymbol(*EntryInfo);
      if (Sect) {
        EntrySections.insert(Sect);
        HasEntrySymbol = true;
      }
    }
  }

  if (!HasEntrySymbol) {
    Module::obj_iterator Obj, ObjEnd = LinkModule.objEnd();
    for (Obj = LinkModule.objBegin(); Obj != ObjEnd; ++Obj) {
      ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*Obj);
      if (!ObjFile)
        continue;
      for (auto &Sect : ObjFile->getSections()) {
        ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
        if (FirstTextSect == nullptr) {
          if (Section->getSize() && Section->isCode()) {
            FirstTextSect = Section;
            break;
          }
        }
      }
      // No point running through the rest of the sections.
      if (FirstTextSect)
        break;
    }
  }
  for (auto &Sec : LinkModule.getScript().getSectionMap().getEntrySections()) {
    bool IsCommonSection = llvm::isa<CommonELFSection>(Sec);
    // Common sections can be entry sections for garbage collection even
    // though they are part of an internal input file.
    if (!Sec->getInputFile()->isInternal() || IsCommonSection)
      EntrySections.insert(Sec);
  }

  addRetainSections(EntrySections);

  auto UndefSymbols = Config.getOptions().getUndefinedSymbolRange();
  auto AddListEntry = [&](llvm::StringRef Name) -> void {
    ResolveInfo *SymInfo = LinkModule.getNamePool().findInfo(Name.str());
    if (!SymInfo)
      return;
    if (SymInfo->isBitCode())
      SymInfo->shouldPreserve(true);
    Section *Sec = getInputSectionForSymbol(*SymInfo);
    if (Sec != nullptr)
      EntrySections.insert(Sec);
    if (SymInfo->getOutputSymbol())
      SymInfo->getOutputSymbol()->setShouldIgnore(false);
  };
  for (auto *UndefSym : UndefSymbols)
    AddListEntry(UndefSym->getName());

  auto &DynExpSymbols = Config.getOptions().getExportDynSymList();
  for (const auto &S : DynExpSymbols)
    AddListEntry(S->getName());

  const auto &SymScopes = Backend.getSymbolScopes();
  LinkerScript::Assignments::iterator Symit, Symite;
  Symite = LinkModule.getScript().getAssignments().end();
  Symit = LinkModule.getScript().getAssignments().begin();
  for (; Symit != Symite; Symit++) {
    ResolveInfo *Info =
        LinkModule.getNamePool().findInfo((*Symit)->getName().str());
    // Bitcode symbols that are "Common" doesnot have an outsymbol. They do
    // have an outSymbol only if they are preserved.
    if (Info != nullptr && Info->isCommon() && Info->getOutputSymbol()) {
      ELFSection *S = Info->getOwningSection();
      EntrySections.insert(S);
    }
  }

  // get the sections those the entry symbols defined in
  if (Config.isNonPIEExecutable() || Config.getOptions().isPIE()) {
    // when building executable
    // 1. the entry symbol is the entry
    LDSymbol *EntrySym =
        LinkModule.getNamePool().findSymbol(Backend.getEntry().str());
    // First, try to use entry_sym specifed by command line option,
    // LD script or target specific symbol. If no success, then try to use the
    // first ".text" section.
    if (EntrySym != nullptr && EntrySym->hasFragRef())
      EntrySections.insert(
          EntrySym->getFragRef()->getFragment()->getOwningSection());
    else if (FirstTextSect)
      EntrySections.insert(FirstTextSect);
    else if (!EntrySections.size()) {
      Config.raise(Diag::no_entry_sym_for_GC);
      return false;
    }

    // 2. the symbols have been seen in dynamice objects are entries
    for (auto &G : LinkModule.getNamePool().getGlobals()) {
      ResolveInfo *Info = G.getValue();
      LDSymbol *Sym = Info->getOutputSymbol();
      if (nullptr == Sym || !Sym->hasFragRef())
        continue;

      if (Config.isDynamicLink() || Config.getOptions().getForceDynamic()) {
        // Skip entry symbolse that have explicitly been marked as local by
        // version script
        const auto &Found = SymScopes.find(Info);
        if (Found != SymScopes.end() && !(Found->second->isGlobal()))
          continue;
      }

      if (!treatSymbolAsEntry(Info)) {
        continue;
      }

      if (Info->getOwningSection() && Info->getOwningSection()->isRetain())
        Info->getOutputSymbol()->setShouldIgnore(false);

      // only the target symbols defined in the concerned sections can be
      // entries
      ELFSection *Sect = Sym->getFragRef()->getFragment()->getOwningSection();
      if (!mayProcessGC(*Sect))
        continue;

      EntrySections.insert(Sect);
    }
  } else {
    // when building shared objects, the global define symbols are entries
    for (auto &G : LinkModule.getNamePool().getGlobals()) {
      ResolveInfo *Info = G.getValue();
      // Bitcode symbols that are "Common" doesnot have an outsymbol. They do
      // have an outSymbol only if they are preserved.
      if (Info->isCommon() && Info->getOutputSymbol()) {
        ELFSection *Sect = Info->getOwningSection();
        EntrySections.insert(Sect);
        continue;
      }
      if (!Info->isDefine() || Info->isLocal() ||
          ((Info->getVisibility() == ResolveInfo::Hidden ||
            Info->getVisibility() == ResolveInfo::Internal) &&
           (Info->isGlobal() || Info->isWeak()) &&
           (Info->isDefine() || Info->isCommon())))
        continue;

      const auto &Found = SymScopes.find(Info);
      // Skip entry symbolse that have explicitly been marked as local by
      // version script
      if (Found != SymScopes.end() && Found->second->isLocal())
        continue;

      LDSymbol *Sym = Info->getOutputSymbol();
      if (nullptr == Sym || !Sym->hasFragRef())
        continue;

      // only the target symbols defined in the concerned sections can be
      // entries
      ELFSection *Sect = Sym->getFragRef()->getFragment()->getOwningSection();
      if (!mayProcessGC(*Sect))
        continue;
      EntrySections.insert(Sect);
    }
  }
  return true;
}

void GarbageCollection::findReferencedSectionsAndSymbols(
    SectionSetTy &EntrySections, SectionSetTy &LiveSet) {
  // list of sections waiting to be processed
  typedef std::queue<std::pair<Section *, Section *>> WorkListTy;
  WorkListTy WorkList;

  if (!EntrySections.size())
    return;

  // start from each entry, resolve the transitive closure
  for (const auto &EntryIt : EntrySections) {
    // add entry point to work list
    WorkList.push(std::make_pair(EntryIt, nullptr));
    LiveSet.insert(EntryIt);

    // add section from the work_list to the referencedSections until every
    // reached sections are added
    while (!WorkList.empty()) {
      std::pair<Section *, Section *> P = WorkList.front();
      WorkList.pop();

      Section *Sect = P.first;

      if (ELFSection *ElfSect = dyn_cast<ELFSection>(Sect)) {
        // A section listed as KEEP in a discarded rule also needs to be checked
        // for references from that section, and those references may need to be
        // kept
        if (!mayProcessGC(*ElfSect) &&
            !(ElfSect->isIgnore() && EntrySections.count(ElfSect)))
          continue;
      }

      if (!markSectionReferenced(Sect))
        continue;

      if (LinkModule.getPrinter()->traceGCLive()) {
        Config.raise(Diag::refers_to)
            << Sect->getDecoratedName(Config.getOptions());
        if (Sect->getInputFile())
          Config.raise(Diag::referenced_input_file)
              << Sect->getInputFile()->getInput()->decoratedPath();
        if (Sect->getOldInputFile())
          Config.raise(Diag::referenced_bc_file)
              << Sect->getOldInputFile()->getInput()->decoratedPath();
        if (!P.second)
          Config.raise(Diag::referenced_by_root_symbol);
        else {
          Config.raise(Diag::referenced_by)
              << P.second->getDecoratedName(Config.getOptions());
          if (P.second->getInputFile())
            Config.raise(Diag::referenced_input_file)
                << P.second->getInputFile()->getInput()->decoratedPath();
          if (P.second->getOldInputFile())
            Config.raise(Diag::referenced_bc_file)
                << P.second->getOldInputFile()->getInput()->decoratedPath();
        }
      }

      // get the section reached list, if the section do not has one, which
      // means no referenced between it and other sections, then skip it
      SectionListTy *ReachList = Reachability.findReachedList(*Sect);
      if (nullptr == ReachList)
        continue;

      // put the reached sections to work list, skip the one already be in
      // referencedSections
      for (Section *ReachedSection : *ReachList) {
        if (!isSectionReferenced(ReachedSection)) {
          WorkList.emplace(ReachedSection, Sect);
          LiveSet.insert(ReachedSection);
        }
      }
    }
  }
}

void GarbageCollection::stripSections(SectionSetTy &S,
                                      bool CommonSectionsOnly) {
  // Traverse all the input Regular and BSS sections, if a section is not found
  // in the ReferencedSections, then it should be garbage collected
  Module::obj_iterator Obj, ObjEnd = LinkModule.objEnd();

  std::vector<std::pair<ELFSection *, LinkerSectionKind>> IgnoredSections;

  LayoutInfo *layoutInfo = LinkModule.getLayoutInfo();
  bool ShouldDemangle = Config.getOptions().shouldDemangle();

  for (Obj = LinkModule.objBegin(); Obj != ObjEnd; ++Obj) {
    ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(*Obj);
    if (!ObjFile)
      continue;
    // CommonSymbols internal input file content can be stripped by garbage
    // collection.
    if (ObjFile->isInternal() && ObjFile != LinkModule.getCommonInternalInput())
      continue;
    for (auto &Sect : ObjFile->getSections()) {
      if (Sect->isBitcode())
        continue;
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      if (!mayProcessGC(*Section))
        continue;
      if (!isSectionReferenced(Section)) {
        bool IsCommonSection = false;
        Input *I = ObjFile->getInput();
        if (CommonELFSection *CommonSection =
                dyn_cast<CommonELFSection>(Section)) {
          I = CommonSection->getOrigin()->getInput();
          IsCommonSection = true;
        }
        // Print the GC collected input section if Tracing is enabled.
        if (Config.getOptions().getPrintGCSections() ||
            LinkModule.getPrinter()->traceGC()) {
          if (CommonELFSection *CommonSection =
                  dyn_cast<CommonELFSection>(Section)) {
            ResolveInfo *CommResolveInfo =
                Backend.getCommonSymbol(CommonSection)->getResolveInfo();
            assert(CommResolveInfo && "Symbol ResolveInfo is missing!");
            std::string DecoratedSymName =
                LinkModule.getNamePool().getDecoratedName(CommResolveInfo,
                                                          ShouldDemangle);
            Config.raise(Diag::trace_gc_symbol)
                << I->decoratedPath() << DecoratedSymName;
          } else
            Config.raise(Diag::trace_gc_section)
                << I->decoratedPath()
                << Section->getDecoratedName(Config.getOptions());
        }
        if (Config.getOptions().isSectionTracingRequested() &&
            Config.getOptions().traceSection(Section->getName().str()))
          Config.raise(Diag::gc_section_info)
              << Section->getDecoratedName(Config.getOptions())
              << I->decoratedPath();
        if (CommonSectionsOnly && !IsCommonSection)
          IgnoredSections.push_back(
              std::make_pair(Section, Section->getKind()));
        else if (layoutInfo)
          layoutInfo->recordGC(Section);
        Section->setKind(LinkerSectionKind::Ignore);
      }
    }
  }

  for (Obj = LinkModule.objBegin(); Obj != ObjEnd; ++Obj) {
    ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(*Obj);
    if (!ObjFile)
      continue;
    if (ObjFile->isInternal() && ObjFile != LinkModule.getCommonInternalInput())
      continue;
    for (auto &Sect : ObjFile->getSections()) {
      if (Sect->isBitcode())
        continue;
      bool NoAllocSection = false;
      bool IsEntrySection = false;
      ELFSection *Section = llvm::dyn_cast<eld::ELFSection>(Sect);
      // Dont keep references from non allocatable sections. This is ELD
      // optimization to reduce memory at runtime.
      if (!Section->isAlloc())
        NoAllocSection = true;
      if (Section->isIgnore())
        continue;
      if (Section->isDiscard())
        continue;
      if (S.find(Sect) != S.end())
        IsEntrySection = true;
      SymbolListTy *ReferredSyms = Reachability.findReachedSymbolList(*Section);
      if (ReferredSyms) {
        SymbolListTy::iterator It, Ite = ReferredSyms->end();
        for (It = ReferredSyms->begin(); It != Ite; It++)
          if (!NoAllocSection || IsEntrySection ||
              ((*It)->getBinding() == ResolveInfo::Local)) {
            (*It)->setShouldIgnore(false);
          }
      }
    }
  }

  for (auto &Sec : IgnoredSections)
    Sec.first->setKind(Sec.second);
}

bool GarbageCollection::treatSymbolAsEntry(ResolveInfo *R) const {
  // Symbol resolved from shared object.
  if (R->isDyn())
    return true;

  // All retain sections are entry
  if (R->getOwningSection() && R->getOwningSection()->isRetain())
    return true;

  if (!R->isDefine() || R->isLocal())
    return false;

  // We trump hidden and absolute symbols are always trumped.
  if (R->isHidden() || R->isAbsolute())
    return false;

  if (Config.getOptions().isPIE() && Config.getOptions().getExportDynamic())
    return true;

  if (Config.getOptions().getExportDynamic())
    return true;

  return false;
}

void GarbageCollection::addRetainSections(SectionSetTy &EntrySections) {
  Module::obj_iterator Obj, ObjEnd = LinkModule.objEnd();
  for (Obj = LinkModule.objBegin(); Obj != ObjEnd; ++Obj) {
    ObjectFile *ObjFile = llvm::dyn_cast<ObjectFile>(*Obj);
    if (!ObjFile)
      continue;
    for (Section *Sect : ObjFile->getSections()) {
      ELFSection *S = llvm::dyn_cast<ELFSection>(Sect);
      if (S && S->isRetain()) {
        EntrySections.insert(S);
        if (LinkModule.getLayoutInfo())
          LinkModule.getLayoutInfo()->recordRetainedSections();
        if (LinkModule.getPrinter()->isVerbose() ||
            Config.getOptions().traceSection(S->getName().str()))
          Config.raise(Diag::retaining_section)
              << S->getName()
              << S->getOriginalInput()->getInput()->decoratedPath();
      }
    }
  }
}
