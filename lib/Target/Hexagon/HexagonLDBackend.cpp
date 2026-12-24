//===- HexagonLDBackend.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "HexagonLDBackend.h"
#include "Hexagon.h"
#include "HexagonAbsoluteStub.h"
#include "HexagonLinuxInfo.h"
#include "HexagonRelocator.h"
#include "HexagonStandaloneInfo.h"
#include "HexagonTLSStub.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/BranchIsland/StubFactory.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/FragUtils.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/LayoutMap/LayoutInfo.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Support/DynamicLibrary.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/Memory.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/ThreadPool.h"
#include "llvm/TargetParser/Triple.h"
#include <atomic>
#include <cstring>
#include <string.h>
#include <string>

using namespace eld;
using namespace llvm;

//===----------------------------------------------------------------------===//
// HexagonLDBackend
//===----------------------------------------------------------------------===//
HexagonLDBackend::HexagonLDBackend(LinkerConfig &Config,
                                   eld::Module &LinkModule, HexagonInfo *Info)
    : GNULDBackend(Config, LinkModule, Info) {
  SmallCommon1Hash = llvm::hash_combine(std::string(".scommon.1"));
  SmallCommon2Hash = llvm::hash_combine(std::string(".scommon.2"));
  SmallCommon4Hash = llvm::hash_combine(std::string(".scommon.4"));
  SmallCommon8Hash = llvm::hash_combine(std::string(".scommon.8"));
  CommonHash = llvm::hash_combine(std::string("COMMON"));

  // Validate Arch options.
  getConfig().getOptions().setValidateArchOptions();
}

bool HexagonLDBackend::initRelocator() {
  if (nullptr == TargetRelocator) {
    TargetRelocator = make<HexagonRelocator>(*this, getConfig(), getModule());
  }
  return true;
}

void HexagonLDBackend::setOptions() {
  if (getConfig().isSharedLibraryOrPIE())
    getConfig().getOptions().setGPSize(0);
}

Relocator *HexagonLDBackend::getRelocator() const {
  assert(nullptr != TargetRelocator);
  return TargetRelocator;
}

Relocation::Type HexagonLDBackend::getCopyRelType() const {
  return llvm::ELF::R_HEX_COPY;
}

bool HexagonLDBackend::finalizeScanRelocations() {
  Fragment *frag = nullptr;
  if (auto *GOTPLT = getGOTPLT())
    if (GOTPLT->hasSectionData())
      frag = *GOTPLT->getFragmentList().begin();
  if (frag)
    defineGOTSymbol(*frag);
  return true;
}

void HexagonLDBackend::doPreLayout() {
  if (getConfig().isStaticLink() && !getConfig().getOptions().getForceDynamic())
    return;

  if (getRelaPLT()) {
    getRelaPLT()->setSize(getRelaPLT()->getRelocationCount() *
                          getRelaEntrySize());
    getModule().addOutputSection(getRelaPLT());
  }
  if (getRelaDyn()) {
    getRelaDyn()->setSize(getRelaDyn()->getRelocationCount() *
                          getRelaEntrySize());
    getModule().addOutputSection(getRelaDyn());
  }
}

void HexagonLDBackend::doPostLayout() {
  SmallDataSection = getModule().getScript().getSectionMap().find(".sdata");
  GNULDBackend::doPostLayout();
}

eld::Expected<void>
HexagonLDBackend::postProcessing(llvm::FileOutputBuffer &OutputSection) {
  eld::Expected<void> expBasePostProcess =
      GNULDBackend::postProcessing(OutputSection);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expBasePostProcess);
  return {};
}

void HexagonLDBackend::reserveTargetDynamicEntries() {
  getDynamicTable()->reserveOne(DT_HEXAGON_VER);
  getDynamicTable()->reserveOne(llvm::ELF::DT_RELACOUNT);
}

void HexagonLDBackend::applyTargetDynamicEntries() {
  getDynamicTable()->applyOne(DT_HEXAGON_VER, 0x3);
  uint32_t relaCount = 0;
  for (auto &it : getRelaDyn()->getRelocations()) {
    if ((*it).getType() == llvm::ELF::R_HEX_RELATIVE)
      relaCount++;
  }
  getDynamicTable()->applyOne(llvm::ELF::DT_RELACOUNT, relaCount);
}

void HexagonLDBackend::defineGOTSymbol(Fragment &Frag) {
  // define symbol _GLOBAL_OFFSET_TABLE_
  if (GOTSymbol != nullptr) {
    GOTSymbol = getModule()
                    .getIRBuilder()
                    ->addSymbol<IRBuilder::Force, IRBuilder::Unresolve>(
                        Frag.getOwningSection()->getInputFile(),
                        "_GLOBAL_OFFSET_TABLE_", ResolveInfo::Object,
                        ResolveInfo::Define, ResolveInfo::Local,
                        0x0, // size
                        0x0, // value
                        make<FragmentRef>(Frag, 0x0), ResolveInfo::Hidden);
  } else {
    GOTSymbol = getModule()
                    .getIRBuilder()
                    ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                        Frag.getOwningSection()->getInputFile(),
                        "_GLOBAL_OFFSET_TABLE_", ResolveInfo::Object,
                        ResolveInfo::Define, ResolveInfo::Local,
                        0x0, // size
                        0x0, // value
                        make<FragmentRef>(Frag, 0x0), ResolveInfo::Hidden);
  }
  GOTSymbol->setShouldIgnore(false);
}
std::optional<bool>
HexagonLDBackend::shouldProcessSectionForGC(const ELFSection &S) const {
  if (S.getType() == llvm::ELF::SHT_HEXAGON_ATTRIBUTES)
    return false;
  return {};
}

unsigned int
HexagonLDBackend::getTargetSectionOrder(const ELFSection &Section) const {
  if (getModule().getScript().getLinkerScriptHasSectionsCommand())
    return SHO_UNDEFINED;

  if (!getConfig().isLinkPartial()) {
    if (Section.getName() == ".got") {
      if (getConfig().getOptions().hasNow())
        return SHO_RELRO;
      return SHO_NON_RELRO_FIRST;
    }

    if (Section.getName() == ".got.plt") {
      if (getConfig().getOptions().hasNow())
        return SHO_RELRO;
      return SHO_NON_RELRO_FIRST;
    }

    if (Section.getName() == ".plt")
      return SHO_PLT;
  }

  if (Section.getName() == ".sdata")
    return SHO_SMALL_DATA;

  return SHO_UNDEFINED;
}

void HexagonLDBackend::initDynamicSections(InputFile &InputFile) {
  GNULDBackend::initDynamicSections(InputFile,
                                    {llvm::ELF::SHT_RELA, 4, 4, 8, 16});
}

void HexagonLDBackend::createAttributeSection() {
  if (AttributeSection)
    return;
  AttributeSection = getModule().createInternalSection(
      Module::InternalInputType::Attributes, LinkerSectionKind::Target,
      ".hexagon.attributes", llvm::ELF::SHT_HEXAGON_ATTRIBUTES, 0, 1);
  AttributeFragment = make<HexagonAttributeFragment>(AttributeSection);
  AttributeSection->addFragment(AttributeFragment);
  if (auto *layoutInfo = getModule().getLayoutInfo())
    layoutInfo->recordFragment(AttributeSection->getInputFile(), AttributeSection,
                            AttributeFragment);
}

void HexagonLDBackend::initTargetSections(ObjectBuilder &Builder) {
  GuardSection = getModule().createInternalSection(
      Module::InternalInputType::Guard, LinkerSectionKind::Internal,
      ".text.guard", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 4);

  bool linkerScriptHasSectionsCommand =
      (getModule().getScript().getLinkerScriptHasSectionsCommand());

  for (int i = HexagonTLSStub::GD; i <= HexagonTLSStub::LDtoLE; ++i) {
    std::string stubName =
        HexagonTLSStub::stubName((HexagonTLSStub::StubType)i).str();
    TLSStubSections[stubName] = getModule().createInternalSection(
        Module::InternalInputType::TLSStub, LinkerSectionKind::Internal,
        ".text." + stubName, llvm::ELF::SHT_PROGBITS,
        llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 4);
  }

  if (linkerScriptHasSectionsCommand)
    return;

  SmallDataSection = getModule().createInternalSection(
      Module::InternalInputType::SmallData, LinkerSectionKind::Internal,
      ".sdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_HEX_GPREL,
      (getConfig().isLinkPartial() ? 0 : 4 * 1024));

  SmallCommon1Section = getModule().createInternalSection(
      Module::InternalInputType::SmallData, LinkerSectionKind::Internal,
      ".scommon.1", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 1);

  SmallCommon2Section = getModule().createInternalSection(
      Module::InternalInputType::SmallData, LinkerSectionKind::Internal,
      ".scommon.2", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 2);

  SmallCommon4Section = getModule().createInternalSection(
      Module::InternalInputType::SmallData, LinkerSectionKind::Internal,
      ".scommon.4", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 4);

  SmallCommon8Section = getModule().createInternalSection(
      Module::InternalInputType::SmallData, LinkerSectionKind::Internal,
      ".scommon.8", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 8);

  StartSection = getModule().createInternalSection(
      Module::InternalInputType::Guard, LinkerSectionKind::Internal, ".start",
      llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 8);
}

void HexagonLDBackend::initTargetSymbols() {
  if (getConfig().isLinkPartial())
    return;
  auto SymbolName = "_GLOBAL_OFFSET_TABLE_";
  // Define the symbol _GLOBAL_OFFSET_TABLE_ if there is a symbol with the
  // same name in input
  GOTSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
              0x0, // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (LDSymbol *GOTSymbol = getGOTSymbol())
    GOTSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  SymbolName = "___end";
  EndOfImageSymbol = getModule().getNamePool().findSymbol(SymbolName);
  if (!EndOfImageSymbol)
    EndOfImageSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Absolute,
                0x0, // size
                0x0, // value
                FragmentRef::null());
  if (EndOfImageSymbol)
    EndOfImageSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  // If linker script, lets not add this symbol.
  if (getModule().getScript().getLinkerScriptHasSectionsCommand()) {
    MSGBaseSymbol = getModule().getNamePool().findSymbol("_MSG_BASE_");
    SmallDataBaseSymbol = getModule().getNamePool().findSymbol("_SDA_BASE_");
    return;
  }
  SymbolName = "_SDA_BASE_";
  SmallDataBaseSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (SmallDataBaseSymbol)
    SmallDataBaseSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;

  SymbolName = "__sbss_start";
  LDSymbol *sbssStart =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (sbssStart)
    sbssStart->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  SymbolName = "__sbss_end";
  LDSymbol *sbssEnd =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), "__sbss_end",
              ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (sbssEnd)
    sbssEnd->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;

  // OSABI for linux and standalone is Sys V - UNIX. Need to see triple
  // for standalone verification
  if (!getConfig().getTargetOptions().getTriple().isOSLinux()) {
    SymbolName = "_TLS_START_";
    TLSBaseSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Hidden);
    if (TLSBaseSymbol)
      TLSBaseSymbol->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    SymbolName = "_TLS_DATA_END_";
    TLSDataEndSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Hidden);
    if (TLSDataEndSymbol)
      TLSDataEndSymbol->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;

    SymbolName = "_TLS_END_";
    TLSEndSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Hidden);
    if (TLSEndSymbol)
      TLSEndSymbol->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;
  }

  if (getConfig().isSharedLibraryOrPIE())
    return;
  SymbolName = "_MSG_BASE_";
  MSGBaseSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null());
  if (MSGBaseSymbol)
    MSGBaseSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
}

bool HexagonLDBackend::initTargetStubs() { return true; }

bool HexagonLDBackend::initBRIslandFactory() {
  if (!getBRIslandFactory()) {
    IslandFactory = make<BranchIslandFactory>(true, getConfig());
  }
  return true;
}

bool HexagonLDBackend::initStubFactory() {
  if (!getStubFactory())
    StubFactoryInstance = make<StubFactory>(
        make<HexagonAbsoluteStub>(getConfig().isSharedLibraryOrPIE()));
  return true;
}

void HexagonLDBackend::mayBeRelax(int, bool &RelaxationFinished) {
  if (getConfig().getOptions().getNoTrampolines()) {
    RelaxationFinished = true;
    return;
  }
  assert(nullptr != getStubFactory() && nullptr != getBRIslandFactory());
  RelaxationFinished = true;
  std::vector<OutputSectionEntry *> OutSections;

  for (auto &O : OutputSectionToFrags) {
    if (O.first && !O.first->getSection()->isCode())
      continue;
    OutSections.push_back(O.first);
  }

  // Insert trampolines
  std::atomic<bool> Finished{true};
  auto InsertTrampolinesForOutputSection = [&](size_t n) {
    OutputSectionEntry *Out = OutSections.at(n);
    std::vector<Fragment *> Frags;
    for (auto &F : OutputSectionToFrags[Out]) {
      if (F->getOwningSection()->isCode()) {
        Frags.push_back(F);
      }
    }
    eld::RegisterTimer T(Out->getName(), "Trampoline Time",
                         getConfig().getOptions().printTimingStats());
    for (auto &F : Frags) {
      for (auto &reloc : F->getOwningSection()->getRelocations()) {
        switch (reloc->getType()) {
        case llvm::ELF::R_HEX_B22_PCREL:
        case llvm::ELF::R_HEX_PLT_B22_PCREL:
        case llvm::ELF::R_HEX_GD_PLT_B22_PCREL:
        case llvm::ELF::R_HEX_LD_PLT_B22_PCREL:
        case llvm::ELF::R_HEX_B15_PCREL:
        case llvm::ELF::R_HEX_B13_PCREL:
        case llvm::ELF::R_HEX_B9_PCREL: {
          Relocation *relocation = llvm::cast<Relocation>(reloc);
          if (!relocation->getSymInfo())
            break;
          // Dont process undefined symbols that dont have a PLT entry.
          if (reloc->getSymInfo()->isUndef() &&
              !reloc->getSymInfo()->isWeakUndef() &&
              !(reloc->getSymInfo()->reserved() & Relocator::ReservePLT))
            continue;
          std::pair<BranchIsland *, bool> branchIsland =
              getStubFactory()->create(*relocation, // relocation
                                       *getModule().getIRBuilder(),
                                       *getBRIslandFactory(), *this,
                                       getConfig());
          if (branchIsland.first && !branchIsland.second) {
            switch (getConfig().getOptions().getStripSymbolMode()) {
            case GeneralOptions::StripAllSymbols:
            case GeneralOptions::StripLocals:
              break;
            default: {
              std::lock_guard<std::mutex> Guard(Mutex);
              // a stub symbol should be local
              ELFSection &symtab = *getSymTab();
              ELFSection &strtab = *getStrTab();

              // increase the size of .symtab and .strtab if needed
              symtab.setSize(symtab.getSize() + sizeof(llvm::ELF::Elf32_Sym));
              symtab.setInfo(symtab.getInfo() + 1);
              strtab.setSize(strtab.getSize() +
                             branchIsland.first->getSymInfo()->getNameSize() +
                             1);
            }
            } // end of switch
            Finished.store(false, std::memory_order_relaxed);
          }
          if (!getConfig().getDiagEngine()->diagnose()) {
            if (getModule().getPrinter()->isVerbose())
              getConfig().raise(Diag::function_has_error)
                  << __PRETTY_FUNCTION__;
            Finished.store(true, std::memory_order_relaxed);
          }
        } break;

        default:
          break;
        }
      }
    }
  };

  if (getConfig().getOptions().getNumThreads() <= 1 ||
      !getConfig().isLinkerRelaxationMultiThreaded()) {
    for (size_t I = 0; I < OutSections.size(); ++I)
      InsertTrampolinesForOutputSection(I);
  } else {
    llvm::parallelFor((size_t)0, OutSections.size(),
                      InsertTrampolinesForOutputSection);
  }
  RelaxationFinished = Finished.load(std::memory_order_relaxed);
}

/// finalizeSymbol - finalize the symbol value
bool HexagonLDBackend::finalizeTargetSymbols() {
  if (getConfig().isLinkPartial())
    return true;

  // Get the pointer to the real end of the image.
  if (EndOfImageSymbol && !EndOfImageSymbol->getScriptDefined()) {
    uint64_t imageEnd = 0;
    for (auto *seg : getELFSegmentTable().getSegmentRange()) {
      if (seg->getType() != llvm::ELF::PT_LOAD)
        continue;
      uint64_t segSz = seg->getPaddr() + seg->getMemsz();
      if (imageEnd < segSz)
        imageEnd = segSz;
    }
    alignAddress(imageEnd, 8);
    EndOfImageSymbol->setValue(imageEnd + 1);
  }

  if (getModule().getScript().getLinkerScriptHasSectionsCommand())
    return true;

  if (SmallDataBaseSymbol) {
    if (SmallDataSection)
      SmallDataBaseSymbol->setValue(SmallDataSection->getAddr());
  }
  if (MSGBaseSymbol) {
    ELFSection *rodata = getModule().getSection(".rodata");
    if (rodata) {
      Fragment *F = rodata->getFirstFragmentInRule();
      if (F) {
        MSGBaseSymbol->setFragmentRef(make<FragmentRef>(*F, 0x0));
        MSGBaseSymbol->setValue(rodata->getAddr());
      }
    }
  }
  ELFSegment *pt_tls =
      getELFSegmentTable().find(llvm::ELF::PT_TLS, llvm::ELF::PF_R, 0);
  if (pt_tls) {
    uint64_t memsz = pt_tls->getMemsz();
    alignAddress(memsz, 8ull);
    pt_tls->setMemsz(memsz);
    uint64_t ptTLSAlign = pt_tls->getAlign();
    alignAddress(ptTLSAlign, 8ull);
    pt_tls->setAlign(ptTLSAlign);
    if (TLSBaseSymbol)
      TLSBaseSymbol->setValue(pt_tls->getVaddr());
    if (TLSDataEndSymbol)
      TLSDataEndSymbol->setValue(pt_tls->getFilesz() + pt_tls->getVaddr());
    if (TLSEndSymbol)
      TLSEndSymbol->setValue(pt_tls->getMemsz() + pt_tls->getVaddr());
    // Update the TLS template size as well.
    setTLSTemplateSize(pt_tls->getMemsz());
  }
  return true;
}

bool HexagonLDBackend::finalizeLayout() {
  if (getConfig().isLinkPartial())
    return true;
  LDSymbol *LWChecksum =
      getModule().getNamePool().findSymbol("__lw_image_layout_checksum");
  if (LWChecksum) {
    uint32_t Checksum = getModule().getImageLayoutChecksum() & 0xFFFFFFFF;
    RegionFragment *R =
        llvm::dyn_cast<RegionFragment>(LWChecksum->getFragRef()->getFragment());
    if (R)
      R->setContent<uint32_t>(Checksum);
  }
  return true;
}

uint64_t HexagonLDBackend::getDefaultTombstoneValue(const Relocation *R) const {
  if (!EndOfImageSymbol)
    return GNULDBackend::getDefaultTombstoneValue(R);
  return EndOfImageSymbol->getValue();
}

bool HexagonLDBackend::DoesOverrideMerge(ELFSection *InputSection) const {
  // FIXME: Should we also add pInputSection->kind() ==
  // LinkerSectionKind::Common, here?
  if (InputSection->getKind() == LinkerSectionKind::Internal)
    return false;
  return (!getModule().getScript().getLinkerScriptHasSectionsCommand() &&
          !getConfig().isLinkPartial() &&
          ((InputSection->getFlags() & llvm::ELF::SHF_HEX_GPREL) ||
           (InputSection->getKind() == LinkerSectionKind::LinkOnce)));
}

/// merge Input Sections
ELFSection *HexagonLDBackend::mergeSection(ELFSection *InputSection) {
  MoveSectionAndSort(InputSection, SmallDataSection);
  return SmallDataSection;
}

uint32_t HexagonLDBackend::getGP() {
  static bool warned = false;
  if (SmallDataBaseSymbol)
    return SmallDataBaseSymbol->getValue();
  if (!warned && getModule().getScript().getLinkerScriptHasSectionsCommand()) {
    getConfig().raise(Diag::sda_base_not_found);
    warned = true;
  }
  if (SmallDataSection == nullptr) {
    getConfig().raise(Diag::small_data_not_found);
    getModule().setFailure(true);
    // prevent warning
    return 1;
  } else {
    return SmallDataSection->getAddr();
  }
}

uint32_t HexagonLDBackend::getMsgBase() const {
  bool linkerScriptHasSectionsCommand =
      getModule().getScript().getLinkerScriptHasSectionsCommand();
  if (linkerScriptHasSectionsCommand) {
    if (!MSGBaseSymbol) {
      getConfig().raise(Diag::msg_base_not_found_linker_script);
      getModule().setFailure(true);
      return 0;
    }
  } else if (MSGBaseSymbol && !MSGBaseSymbol->hasFragRef()) {
    getConfig().raise(Diag::msg_base_not_found_no_linker_script);
    getModule().setFailure(true);
    return 0;
  }
  return MSGBaseSymbol->getValue();
}

/// allocateCommonSymbols - allocate common symbols in the corresponding
/// sections. This is called at pre-layout stage.
bool HexagonLDBackend::allocateCommonSymbols() {
  if (!getModule().getCommonSymbols().size())
    return true;

  eld::RegisterTimer T("Allocate Common Symbols",
                       "Hexagon Allocate Common Symbols",
                       getConfig().getOptions().printTimingStats());

  for (auto &common_sym : getModule().getCommonSymbols()) {
    LDSymbol *com_sym = common_sym->getOutputSymbol();
    std::string internalSectionName = computeInternalCommonSectionName(com_sym);
    // For common symbols, alignment = symbol value.
    ELFSection *S = getModule().createCommonELFSection(
        internalSectionName, com_sym->getValue(),
        common_sym->getResolvedOrigin());

    Fragment *frag =
        make<FillFragment>(getModule(), 0x0, (com_sym)->getSize(), S,
                           /*alignment=*/com_sym->getValue());
    S->addFragmentAndUpdateSize(frag);
    (com_sym)->setFragmentRef(make<FragmentRef>(*frag, 0));
  }
  return true;
}

bool HexagonLDBackend::MoveSectionAndSort(ELFSection *From, ELFSection *To) {
  ObjectBuilder builder(getConfig(), getModule());
  if (!From->hasFragments())
    return true;

  if (builder.moveSection(From, To)) {
    std::sort(To->getFragmentList().begin(), To->getFragmentList().end(),
              [](Fragment *A, Fragment *B) {
                return (A->getAlignment() < B->getAlignment());
              });
    From->setMatchedLinkerScriptRule(To->getMatchedLinkerScriptRule());
    From->setOutputSection(To->getOutputSection());
    builder.mayChangeSectionTypeOrKind(To->getOutputELFSection(), From);
    builder.updateSectionFlags(To, From);
  }
  // Clear.
  return true;
}

void HexagonLDBackend::mayWarnSection(ELFSection *sect) const {
  StringRef sectionName = sect->getName();
  // If the section has some sort of flag, no need to worry.
  if (sect->getFlags() != 0)
    return;
  bool raiseWarn = llvm::StringSwitch<bool>(sectionName)
                       .StartsWith(".sdata", true)
                       .StartsWith(".gnu.linkonce", true)
                       .StartsWith(".tcm", true)
                       .Default(false);
  if (raiseWarn) {
    getConfig().raise(Diag::section_does_not_have_proper_permissions)
        << sectionName << sect->getInputFile()->getInput()->decoratedPath();
    return;
  }
  GNULDBackend::mayWarnSection(sect);
}

int32_t HexagonLDBackend::getPacketOffset(const Relocation &Reloc) const {
  bool isPCREL = false;
  switch (Reloc.getType()) {
  case llvm::ELF::R_HEX_32_PCREL:
  case llvm::ELF::R_HEX_6_PCREL_X:
  case llvm::ELF::R_HEX_B13_PCREL:
  case llvm::ELF::R_HEX_B13_PCREL_X:
  case llvm::ELF::R_HEX_B15_PCREL:
  case llvm::ELF::R_HEX_B15_PCREL_X:
  case llvm::ELF::R_HEX_B22_PCREL:
  case llvm::ELF::R_HEX_B22_PCREL_X:
  case llvm::ELF::R_HEX_B32_PCREL_X:
  case llvm::ELF::R_HEX_B7_PCREL:
  case llvm::ELF::R_HEX_B7_PCREL_X:
  case llvm::ELF::R_HEX_B9_PCREL:
  case llvm::ELF::R_HEX_B9_PCREL_X:
  case llvm::ELF::R_HEX_PLT_B22_PCREL:
    isPCREL = true;
    break;
  default:
    break;
  }

  if (!isPCREL)
    return 0;

  const Fragment *frag = Reloc.getTargetRef()->getFragment();
  llvm::StringRef RegionStr = getRegionFromFragment(frag);
  uint32_t offset = Reloc.getTargetRef()->getOffset();
  assert(offset < frag->getSize() && "Offset is greater than fragment size!");
  const char *start = RegionStr.data();
  const char *regionAtOffset = start + offset;
  uint32_t maxInstructionsToCheck = 0;

  while ((regionAtOffset != start) && (maxInstructionsToCheck < 4)) {
    uint32_t wordAtRegion;

    memcpy(
        &wordAtRegion,
        reinterpret_cast<const uint32_t *>(regionAtOffset - sizeof(uint32_t)),
        sizeof(wordAtRegion));
    if (((wordAtRegion & MASK_END_PACKET) == END_OF_PACKET) ||
        ((wordAtRegion & MASK_END_PACKET) == END_OF_DUPLEX))
      break;
    regionAtOffset -= sizeof(uint32_t);
  }
  return ((start + offset) - regionAtOffset);
}

bool HexagonLDBackend::ltoNeedAssembler() {
  if (getConfig().getOptions().getLtoUseAssembler())
    return true;
  if (getConfig().getOptions().hasLTOAsmFile())
    return true;
  return false;
}

bool HexagonLDBackend::ltoCallExternalAssembler(const std::string &Input,
                                                std::string RelocModel,
                                                const std::string &Output) {
  bool traceLTO = getConfig().getOptions().traceLTO();
  // Invoke assembler.
  std::string assembler = "llvm-mc";

  llvm::ErrorOr<std::string> assemblerPath =
      llvm::sys::findProgramByName(assembler);
  if (!assemblerPath) {
    // Look for the assembler within the folder where the linker is
    std::string apath = getConfig().getOptions().getLinkerPath();
    apath += "/" + assembler;
    if (!llvm::sys::fs::exists(apath))
      llvm::report_fatal_error("Assembler not found!\n");
    else
      assemblerPath = apath;
  }

  std::string triple =
      "-triple=" + getConfig().getTargetOptions().getTriple().str();
  std::string cpu = "-mcpu=" + getConfig().getTargetOptions().getTargetCPU();

  std::vector<StringRef> assemblerArgs;
  assemblerArgs.push_back(assemblerPath->c_str());
  assemblerArgs.push_back(triple.c_str());
  assemblerArgs.push_back(cpu.c_str());
  assemblerArgs.push_back("-filetype=obj");

  // Do target feature
  assemblerArgs.push_back(Input.c_str());
  assemblerArgs.push_back("-o");
  assemblerArgs.push_back(Output.c_str());
  if (getConfig().getOptions().asmopts())
    for (auto i : getConfig().getOptions().getAsmOptionRange())
      assemblerArgs.push_back(i.c_str());

  if (traceLTO) {
    std::stringstream ss;
    for (auto s : assemblerArgs) {
      if (s.data())
        ss << s.data() << " ";
    }
    getConfig().raise(Diag::process_launch) << ss.str();
  }

  int exec = llvm::sys::ExecuteAndWait(assemblerPath->c_str(), assemblerArgs);
  if (exec)
    return false;
  return true;
}

void HexagonLDBackend::AddLTOOptions(std::vector<std::string> &Options) {
  Options.push_back("-hexagon-small-data-threshold=" +
                    std::to_string(getConfig().getOptions().getGPSize()));
}

void HexagonLDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

// Create GOT entry.
HexagonGOT *HexagonLDBackend::createGOT(GOT::GOTType T, ResolveInfo *R) {

  traceGOTCreation(T, R);
  // If we are creating a GOT, always create a .got.plt.
  if (!getGOTPLT()->hasFragments()) {
    LDSymbol *Dynamic = getModule().getNamePool().findSymbol("_DYNAMIC");
    HexagonGOTPLT0::Create(getGOTPLT(),
                           Dynamic ? Dynamic->getResolveInfo() : nullptr);
  }

  HexagonGOT *G = nullptr;
  bool GOT = true;
  switch (T) {
  case GOT::Regular:
    G = HexagonGOT::Create(getGOT(), R);
    break;
  case GOT::GOTPLT0:
    G = llvm::dyn_cast<HexagonGOT>(*getGOTPLT()->getFragmentList().begin());
    GOT = false;
    break;
  case GOT::GOTPLTN: {
    // No PLT0 for immediate binding.
    Fragment *PLT0 = getConfig().getOptions().hasNow()
                         ? nullptr
                         : *getPLT()->getFragmentList().begin();
    G = HexagonGOTPLTN::Create(getGOTPLT(), R, PLT0);
    GOT = false;
    break;
  }
  case GOT::TLS_GD:
    G = HexagonGDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_LD:
    G = HexagonLDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_IE:
    G = HexagonIEGOT::Create(getGOT(), R);
    break;
  default:
    assert(0);
    break;
  }
  if (R) {
    if (GOT) {
      reportErrorIfGOTIsDiscarded(R);
      recordGOT(R, G);
    } else {
      reportErrorIfGOTPLTIsDiscarded(R);
      recordGOTPLT(R, G);
    }
  }
  return G;
}

// Record GOT entry.
void HexagonLDBackend::recordGOT(ResolveInfo *I, HexagonGOT *G) {
  GOTEntries[I] = G;
}

// Record GOTPLT entry.
void HexagonLDBackend::recordGOTPLT(ResolveInfo *I, HexagonGOT *G) {
  GOTPLTEntries[I] = G;
}

// Find an entry in the GOT.
HexagonGOT *HexagonLDBackend::findEntryInGOT(ResolveInfo *I) const {
  auto Entry = GOTEntries.find(I);
  if (Entry == GOTEntries.end())
    return nullptr;
  return Entry->second;
}

// Create PLT entry.
HexagonPLT *HexagonLDBackend::createPLT(ResolveInfo *R) {
  bool hasNow = getConfig().getOptions().hasNow();
  tracePLTCreation(R);

  reportErrorIfPLTIsDiscarded(R);

  // If there is no entries GOTPLT and PLT, we dont have a PLT0.
  if (!hasNow && !getPLT()->hasFragments()) {
    HexagonPLT0::Create(*getModule().getIRBuilder(),
                        createGOT(GOT::GOTPLT0, nullptr), getPLT(), nullptr);
  }
  HexagonPLT *P = HexagonPLTN::Create(*getModule().getIRBuilder(),
                                      createGOT(GOT::GOTPLTN, R), getPLT(), R);
  // init the corresponding rel entry in .rela.plt
  Relocation &rela_entry = *getRelaPLT()->createOneReloc();
  rela_entry.setType(llvm::ELF::R_HEX_JMP_SLOT);
  Fragment *F = P->getGOT();
  rela_entry.setTargetRef(make<FragmentRef>(*F, 0));
  rela_entry.setSymInfo(R);
  if (R)
    recordPLT(R, P);
  return P;
}

// Record GOT entry.
void HexagonLDBackend::recordPLT(ResolveInfo *I, HexagonPLT *P) {
  PLTEntries[I] = P;
}

// Find an entry in the GOT.
HexagonPLT *HexagonLDBackend::findEntryInPLT(ResolveInfo *I) const {
  auto Entry = PLTEntries.find(I);
  if (Entry == PLTEntries.end())
    return nullptr;
  return Entry->second;
}

// Create a stub for GD and LDToLE, GDToIE transformations.
HexagonTLSStub *HexagonLDBackend::createTLSStub(HexagonTLSStub::StubType T) {
  std::string stubName = HexagonTLSStub::stubName(T).str();
  HexagonTLSStub *S = findTLSStub(stubName);
  if (S)
    return S;
  switch (T) {
  case HexagonTLSStub::GD:
    S = HexagonGDStub::Create(getModule(), getConfig(),
                              TLSStubSections[stubName]);
    break;
  case HexagonTLSStub::GDtoIE:
    S = HexagonGDIEStub::Create(getModule(), getConfig(),
                                TLSStubSections[stubName]);
    break;
  case HexagonTLSStub::LDtoLE:
    S = HexagonLDLEStub::Create(getModule(), getConfig(),
                                TLSStubSections[stubName]);
    break;
  }
  recordTLSStub(stubName, S);
  return S;
}

void HexagonLDBackend::recordTLSStub(std::string stubName, HexagonTLSStub *S) {
  TLSStubsByName[stubName] = S;
}

Stub *HexagonLDBackend::getBranchIslandStub(Relocation *Reloc,
                                            int64_t targetValue) const {
  (void)Reloc;
  (void)targetValue;
  return *(getStubFactory()->getAllStubs().cbegin());
}

HexagonTLSStub *HexagonLDBackend::findTLSStub(std::string stubName) {
  auto s = TLSStubsByName.find(stubName);
  if (s != TLSStubsByName.end())
    return s->getValue();
  return nullptr;
}

bool HexagonLDBackend::readSection(InputFile &LinkInput, ELFSection *S) {
  switch (S->getKind()) {
  case LinkerSectionKind::Target:
    if (S->getType() == llvm::ELF::SHT_HEXAGON_ATTRIBUTES) {
      if (!AttributeSection)
        createAttributeSection();
      AttributeFragment->update(*S, *getConfig().getDiagEngine(),
                                *llvm::dyn_cast<ObjectFile>(&LinkInput),
                                getModule().getLayoutInfo());
      return true;
    }
    break;
  default:
    break;
  }

  return GNULDBackend::readSection(LinkInput, S);
}

bool HexagonLDBackend::addSymbols() {
  eld::ObjectLinker *ObjLinker = getModule().getLinker()->getObjLinker();
  if (getModule().getNeedLTOToBeInvoked() && !ObjLinker->isPostLTOPhase())
    return true;
  if (!getModule().getLinker()->getObjLinker()->provideGlobalSymbolAndContents(
          "__lw_image_layout_checksum", 4, 4))
    return false;
  return true;
}

//===----------------------------------------------------------------------===//
/// createHexagonLDBackend - the help function to create corresponding
/// HexagonLDBackend
GNULDBackend *createHexagonLDBackend(LinkerConfig &Config,
                                     eld::Module &LinkModule) {
  if (Config.getTargetOptions().getTriple().isOSLinux())
    return make<HexagonLDBackend>(Config, LinkModule,
                                  make<HexagonLinuxInfo>(Config));
  return make<HexagonLDBackend>(Config, LinkModule,
                                make<HexagonStandaloneInfo>(Config));
}

std::string HexagonLDBackend::computeInternalCommonSectionName(
    const LDSymbol *comSym) const {
  int8_t maxGPSize = getConfig().getOptions().getGPSize();
  uint32_t shndx = comSym->getSectionIndex();
  LDSymbol::SizeType comSymSize = comSym->getSize();

  switch (shndx) {
  case llvm::ELF::SHN_HEXAGON_SCOMMON_1:
    return std::string(".scommon.1.") + comSym->getNameData();
  case llvm::ELF::SHN_HEXAGON_SCOMMON_2:
    return std::string(".scommon.2.") + comSym->getNameData();
  case llvm::ELF::SHN_HEXAGON_SCOMMON_4:
    return std::string(".scommon.4.") + comSym->getNameData();
  case llvm::ELF::SHN_HEXAGON_SCOMMON_8:
    return std::string(".scommon.8.") + comSym->getNameData();
  default:
    if (comSymSize <= 1 && maxGPSize >= 1)
      return std::string(".scommon.1.") + comSym->getNameData();
    else if (comSymSize <= 2 && maxGPSize >= 2)
      return std::string(".scommon.2.") + comSym->getNameData();
    else if (comSymSize <= 4 && maxGPSize >= 4)
      return std::string(".scommon.4.") + comSym->getNameData();
    else if (comSymSize <= 8 && maxGPSize >= 8)
      return std::string(".scommon.8.") + comSym->getNameData();
    else
      return std::string("COMMON.") + comSym->getNameData();
  }
}

//===----------------------------------------------------------------------===//
// Force static initialization.
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeHexagonLDBackend() {
  // Register the linker backend
  eld::TargetRegistry::RegisterGNULDBackend(TheHexagonTarget,
                                            createHexagonLDBackend);
}
