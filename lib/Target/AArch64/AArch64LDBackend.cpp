//===- AArch64LDBackend.cpp------------------------------------------------===//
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

#include "AArch64LDBackend.h"
#include "AArch64.h"
#include "AArch64Errata843419Stub.h"
#include "AArch64FarcallStub.h"
#include "AArch64Info.h"
#include "AArch64InsnHelpers.h"
#include "AArch64LinuxInfo.h"
#include "AArch64Relocator.h"
#include "eld/BranchIsland/BranchIslandFactory.h"
#include "eld/BranchIsland/StubFactory.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MemoryRegion.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Object/ELFTypes.h"
#include "llvm/Support/AArch64AttributeParser.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Program.h"
#include "llvm/TargetParser/Triple.h"
#include <cstring>

using namespace eld;
using namespace llvm;

//===----------------------------------------------------------------------===//
// AArch64LDBackend
//===----------------------------------------------------------------------===//
AArch64LDBackend::AArch64LDBackend(LinkerConfig &Config,
                                   eld::Module &LinkModule, TargetInfo *Info)
    : GNULDBackend(Config, LinkModule, Info) {}

AArch64LDBackend::~AArch64LDBackend() = default;

bool AArch64LDBackend::initBRIslandFactory() {
  if (!getBRIslandFactory()) {
    IslandFactory = make<BranchIslandFactory>(false, getConfig());
  }
  if (nullptr == Erratum843419IslandFactory)
    Erratum843419IslandFactory = make<AArch64ErrataIslandFactory>(getConfig());

  return true;
}

bool AArch64LDBackend::initStubFactory() {
  if (!getStubFactory())
    StubFactoryInstance = make<StubFactory>(
        *make<AArch64FarcallStub>(getConfig().getOptions().isPIE() ||
                                  getConfig().getOptions().getPicVeneer()));
  if (nullptr == Erratum843419StubFactory)
    Erratum843419StubFactory =
        make<AArch64ErrataFactory>(make<AArch64Errata843419Stub>());
  return true;
}

void AArch64LDBackend::initDynamicSections(InputFile &InputFile) {
  GNULDBackend::initDynamicSections(InputFile,
                                    {llvm::ELF::SHT_RELA, 8, 8, 8, 16});
}

void AArch64LDBackend::initTargetSections(ObjectBuilder &) {

  createGNUPropertySection(false);
}

void AArch64LDBackend::initTargetSymbols() {
  // Define the symbol _GLOBAL_OFFSET_TABLE_ if there is a symbol with the
  // same name in input
  auto SymbolName = "_GLOBAL_OFFSET_TABLE_";
  if (!getConfig().isLinkPartial()) {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::AsReferred, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::Script), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                FragmentRef::null(), ResolveInfo::Hidden);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    if (LDSymbol *GOTSymbol = getGOTSymbol())
      GOTSymbol->setShouldIgnore(false);
  }
}

bool AArch64LDBackend::initRelocator() {
  if (nullptr == TargetRelocator) {
    TargetRelocator = make<AArch64Relocator>(*this, getConfig(), getModule());
  }
  return true;
}

bool AArch64LDBackend::processInputFiles(
    std::vector<InputFile *> &Inputs) {
  if (!GNUPropertyFragment)
    return getConfig().getDiagEngine()->diagnose();
  // Only keep the features which all input files have.
  uint32_t Common = ~0u;
  for (auto &I : Inputs) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(I);
    if (!ObjFile)
      continue;
    if (!ObjFile->getSize())
      continue;
    processInputFile(I);
    uint32_t Features = 0;
    auto Iter = GNUPropertyFeaturesByInput.find(I);
    if (Iter != GNUPropertyFeaturesByInput.end())
      Features = Iter->second;
    Common &= Features;
  }
  GNUPropertyFragment->resetFlag(~Common);
  return getConfig().getDiagEngine()->diagnose();
}

bool AArch64LDBackend::processInputFile(InputFile *In) {
  // Create features
  uint32_t features = 0;
  bool HasWarning = false;
  auto Iter = GNUPropertyFeaturesByInput.find(In);
  if (Iter != GNUPropertyFeaturesByInput.end())
    features = Iter->second;
  if (getConfig().getOptions().hasForceBTI() &&
      !(features & llvm::ELF::GNU_PROPERTY_AARCH64_FEATURE_1_BTI)) {
    features |= llvm::ELF::GNU_PROPERTY_AARCH64_FEATURE_1_BTI;
    GNUPropertyFragment->updateInfo(features);
    GNUPropertyFeaturesByInput[In] = features;
    getConfig().raise(Diag::no_feature_found_in_file)
        << "BTI features recorded" << In->getInput()->decoratedPath();
    HasWarning = true;
  }
  if (getConfig().getOptions().hasForcePACPLT() &&
      !(features & llvm::ELF::GNU_PROPERTY_AARCH64_FEATURE_1_PAC)) {
    features |= llvm::ELF::GNU_PROPERTY_AARCH64_FEATURE_1_PAC;
    GNUPropertyFragment->updateInfo(features);
    GNUPropertyFeaturesByInput[In] = features;
    getConfig().raise(Diag::no_feature_found_in_file)
        << "PAC features recorded" << In->getInput()->decoratedPath();
    HasWarning = true;
  }
  return !HasWarning;
}

Relocator *AArch64LDBackend::getRelocator() const {
  assert(nullptr != TargetRelocator);
  return TargetRelocator;
}

Relocation::Type AArch64LDBackend::getCopyRelType() const {
  return llvm::ELF::R_AARCH64_COPY;
}

void AArch64LDBackend::doPreLayout() {
  if (!getConfig().isLinkPartial()) {
    getRelaPLT()->setSize(getRelaPLT()->getRelocationCount() *
                          getRelaEntrySize());
    getRelaDyn()->setSize(getRelaDyn()->getRelocationCount() *
                          getRelaEntrySize());
    getModule().addOutputSection(getRelaPLT());
    getModule().addOutputSection(getRelaDyn());
  }
  TLSDataSection = getModule().getScript().getSectionMap().find(".tdata");
  TLSBSSSection = getModule().getScript().getSectionMap().find(".tbss");
}

void AArch64LDBackend::initSegmentFromLinkerScript(ELFSegment *Segment) {
  auto sect = Segment->begin(), SectEnd = Segment->end();
  bool IsPrevBSS = false;
  bool HasMixedBSS = false;
  ELFSection *LastMixedNonBSSSection = nullptr;

  for (sect = Segment->begin(); sect != SectEnd; ++sect) {
    ELFSection *cur = (*sect)->getSection();
    if (IsPrevBSS && !cur->isNoBits()) {
      HasMixedBSS = true;
      LastMixedNonBSSSection = cur;
    }
    IsPrevBSS = cur->isNoBits();
  }

  if (LastMixedNonBSSSection)
    HasMixedBSS = true;

  if (HasMixedBSS) {
    for (sect = Segment->begin(); sect != SectEnd; ++sect) {
      ELFSection *cur = (*sect)->getSection();

      if (cur == LastMixedNonBSSSection)
        break;

      if (cur->isNoBits())
        continue;

      // Convert to PROBIT
      cur->setType(llvm::ELF::SHT_PROGBITS);
      cur->setKind(LinkerSectionKind::Regular);
      getConfig().raise(Diag::warn_mix_bss_section)
          << LastMixedNonBSSSection->getName() << cur->getName();
    }
  }
}

void AArch64LDBackend::reserveTargetDynamicEntries() {
  getDynamicTable()->reserveOne(llvm::ELF::DT_RELACOUNT);
}

void AArch64LDBackend::applyTargetDynamicEntries() {
  uint32_t RelaCount = 0;
  for (auto &R : getRelaDyn()->getRelocations()) {
    if (R->getType() == llvm::ELF::R_AARCH64_RELATIVE)
      RelaCount++;
  }
  getDynamicTable()->applyOne(llvm::ELF::DT_RELACOUNT, RelaCount);
}

unsigned int
AArch64LDBackend::getTargetSectionOrder(const ELFSection &Section) const {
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

  return SHO_UNDEFINED;
}

void AArch64LDBackend::mayBeRelax(int Pass, bool &Finished) {
  if (getConfig().getOptions().getNoTrampolines()) {
    Finished = true;
    return;
  }

  assert(nullptr != getStubFactory() && nullptr != getBRIslandFactory());
  Finished = true;

  if (getConfig().getOptions().getFixCortexA53Erratum843419() && Pass == 0) {
    if (scanErrata843419())
      Finished = false;
  }

  // check branch relocs and create the related stubs if needed
  Module::obj_iterator input, InEnd = getModule().objEnd();
  for (input = getModule().objBegin(); input != InEnd; ++input) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(*input);
    if (!ObjFile)
      continue;
    for (auto &rs : ObjFile->getRelocationSections()) {
      if (rs->isIgnore())
        continue;
      if (rs->isDiscard())
        continue;
      for (auto &reloc : rs->getLink()->getRelocations()) {
        switch (reloc->getType()) {
        case llvm::ELF::R_AARCH64_CALL26:
        case llvm::ELF::R_AARCH64_JUMP26: {
          Relocation *relocation = llvm::cast<Relocation>(reloc);
          if (!relocation->getSymInfo())
            break;
          if (relocation->getSymInfo()->isUndef() &&
              !relocation->shouldUsePLTAddr())
            continue;
          std::pair<BranchIsland *, bool> BranchIsland =
              getStubFactory()->create(*relocation, // relocation
                                       *getModule().getIRBuilder(),
                                       *getBRIslandFactory(), *this,
                                       getConfig());
          if (BranchIsland.first && !BranchIsland.second) {
            switch (getConfig().getOptions().getStripSymbolMode()) {
            case GeneralOptions::StripAllSymbols:
            case GeneralOptions::StripLocals:
              break;
            default: {
              // a stub symbol should be local
              ELFSection &symtab = *getSymTab();
              ELFSection &strtab = *getStrTab();

              // increase the size of .symtab and .strtab if needed
              symtab.setSize(symtab.getSize() + sizeof(llvm::ELF::Elf64_Sym));
              symtab.setInfo(symtab.getInfo() + 1);
              strtab.setSize(strtab.getSize() +
                             BranchIsland.first->getSymInfo()->getNameSize() +
                             1);
            }
            } // end of switch
            Finished = false;
          }
        } break;

        default:
          break;
        }
      }
    }
  }
}

// Return whether this is a 3-insn erratum sequence.
bool AArch64LDBackend::isErratum843419Sequence(uint32_t Insn1, uint32_t Insn2,
                                               uint32_t Insn3) {
  unsigned rt1, rt2;
  bool load, pair;

  // The 2nd insn is a single register load or store; or register pair
  // store.
  if (AArch64InsnHelpers::mem_op_p(Insn2, &rt1, &rt2, &pair, &load) &&
      (!pair || (pair && !load))) {
    // The 3rd insn is a load or store instruction from the "Load/store
    // register (unsigned immediate)" encoding class, using Rn as the
    // base address register.
    if (AArch64InsnHelpers::ldst_uimm(Insn3) &&
        (AArch64InsnHelpers::rn(Insn3) == AArch64InsnHelpers::rd(Insn1)))
      return true;
  }
  return false;
}

bool AArch64LDBackend::scanErrata843419() {
  LinkerScript &script = getModule().getScript();
  SectionMap::OutputSectionEntryDescList::iterator out,
      OutBegin = script.getSectionMap().getOutputSections().begin(),
      OutEnd = script.getSectionMap().getOutputSections().end();
  out = OutBegin;
  bool updated = false;
  for (; out != OutEnd; ++out) {
    OutputSectionEntry::iterator in, InBegin, InEnd;
    InBegin = (*out)->begin();
    InEnd = (*out)->end();
    for (in = InBegin; in != InEnd; ++in) {
      ELFSection *section = (*in)->getSection();
      if (section->getSize()) {
        llvm::SmallVectorImpl<Fragment *>::iterator
            it = section->getFragmentList().begin(),
            ie = section->getFragmentList().end();
        while (it != ie) {
          RegionFragment *frag = llvm::dyn_cast<RegionFragment>(*it);
          if (!frag) {
            ++it;
            continue;
          }
          if (!frag->getOwningSection()->isCode()) {
            ++it;
            continue;
          }
          if ((frag->getOffset(getConfig().getDiagEngine()) +
               AArch64InsnHelpers::InsnSize * 3) > frag->getSize()) {
            ++it;
            continue;
          }
          uint64_t vma = frag->getOutputELFSection()->getAddr() +
                         frag->getOffset(getConfig().getDiagEngine());
          uint32_t offset = 0;
          while ((offset + 3 * AArch64InsnHelpers::InsnSize) <=
                 frag->getSize()) {
            unsigned page_offset = ((vma + offset) & 0xFFF);
            if ((page_offset != 0xFF8) && (page_offset != 0xFFC)) {
              offset += AArch64InsnHelpers::InsnSize;
              continue;
            }
            uint32_t insns[4];
            const char *data = frag->getRegion().data() + offset;
            std::memcpy(insns, data, 3 * AArch64InsnHelpers::InsnSize);
            AArch64InsnHelpers::InsnType insn1 = insns[0];
            unsigned insn_offset = 0;
            if (AArch64InsnHelpers::is_adrp(insns[0])) {
              AArch64InsnHelpers::InsnType insn2 = insns[1];
              AArch64InsnHelpers::InsnType insn3 = insns[2];
              bool do_report = false;
              if (isErratum843419Sequence(insn1, insn2, insn3)) {
                do_report = true;
                insn_offset = offset + (2 * AArch64InsnHelpers::InsnSize);
              } else if ((offset + 4 * AArch64InsnHelpers::InsnSize) <=
                         frag->getSize()) {
                // Optionally we can have an insn between ins2 and ins3
                // And insn_opt must not be a branch.
                if (!AArch64InsnHelpers::b(insns[2]) &&
                    !AArch64InsnHelpers::bl(insns[2]) &&
                    !AArch64InsnHelpers::blr(insns[2]) &&
                    !AArch64InsnHelpers::br(insns[2])) {
                  // And insn_opt must not write to dest reg in insn1. However
                  // we do a conservative scan, which means we may fix/report
                  // more than necessary, but it doesn't hurt.

                  std::memcpy(insns, data, 4 * AArch64InsnHelpers::InsnSize);
                  AArch64InsnHelpers::InsnType insn4 = insns[3];
                  if (isErratum843419Sequence(insn1, insn2, insn4)) {
                    do_report = true;
                    insn_offset = offset + (3 * AArch64InsnHelpers::InsnSize);
                  }
                }
              }
              if (do_report) {
                createErratum843419Stub(frag, insn_offset);
                // Now since a new fragment has been inserted, the fragment
                // needs to be reset.
                ie = section->getFragmentList().end();
                auto SectionFragments = section->getFragmentList();
                it = std::find(SectionFragments.begin(), SectionFragments.end(),
                               frag);
                updated = true;
              }
            }
            offset += AArch64InsnHelpers::InsnSize;
          } // for each fragment.
          ++it;
        } // for each section
      }
    } // for each output section
  }

  return updated;
}

void AArch64LDBackend::createErratum843419Stub(Fragment *Frag,
                                               uint32_t Offset) {
  BranchIsland *BranchIsland = Erratum843419StubFactory->create(
      Frag, Offset, *getModule().getIRBuilder(), *Erratum843419IslandFactory);
  switch (getConfig().getOptions().getStripSymbolMode()) {
  case GeneralOptions::StripAllSymbols:
  case GeneralOptions::StripLocals:
    break;
  default: {
    ELFSection &symtab = *(getSymTab());
    ELFSection &strtab = *(getStrTab());
    symtab.setSize(symtab.getSize() + (sizeof(llvm::ELF::Elf64_Sym) * 2));
    symtab.setInfo(symtab.getInfo() + 2);
    strtab.setSize(strtab.getSize() +
                   (BranchIsland->getSymInfo()->getNameSize() * 2) + 2);
  } break;
  }

  // Adjust any relocation pointing to that location to the copied location
  InputFile *input = Frag->getOwningSection()->getInputFile();
  ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(input);
  if (!ObjFile)
    return;
  for (auto &rs : ObjFile->getRelocationSections()) {
    if (rs->isIgnore())
      continue;
    if (rs->isDiscard())
      continue;

    if (rs->getLink() != Frag->getOwningSection())
      continue;

    for (auto &relocation : rs->getLink()->getRelocations()) {
      // bypass the reloc if the symbol is in the discarded input section
      ResolveInfo *info = relocation->getSymInfo();

      if (!info->getOutputSymbol()->hasFragRef() &&
          ResolveInfo::Section == info->getType() &&
          ResolveInfo::Undefined == info->getDesc())
        continue;

      ELFSection *target_sect =
          relocation->getTargetRef()->getFragment()->getOwningSection();
      // bypass the reloc if the section where it sits will be discarded.
      if (target_sect->isDiscard() || target_sect->isIgnore())
        continue;

      // one location only has one relocation
      if (relocation->getTargetRef()->getFragment() == Frag &&
          relocation->getTargetRef()->getOffset() == Offset) {
        relocation->getTargetRef()->setFragment(BranchIsland->getStub());
        relocation->getTargetRef()->setOffset(0);
        break;
      }

    } // for all relocations
  } // for all relocation section
}

bool AArch64LDBackend::finalizeTargetSymbols() {
  if (LDSymbol *GOTSymbol = getGOTSymbol()) {
    GOTSymbol->setValue(getGOT()->getOutputSection()->getSection()->getAddr());
  }
  return true;
}

bool AArch64LDBackend::finalizeScanRelocations() {
  if (!getConfig().isStaticLink())
    return true;

  if (!getPLT())
    return true;

  for (Fragment *F : getPLT()->getFragmentList()) {
    auto *plt = llvm::dyn_cast<AArch64PLT>(F);
    if (!plt)
      continue;
    ResolveInfo *SymInfo = plt->getSymInfo();
    if (!SymInfo || !SymInfo->isIFunc() || !SymInfo->hasIFuncDirectRef() ||
        !SymInfo->hasIFuncNeedsGOT())
      continue;

    AArch64GOT *G = AArch64GOT::Create(getGOT(), SymInfo);

    FragmentRef *PLTFragRef = make<FragmentRef>(*plt, 0);
    Relocation *r = Relocation::Create(llvm::ELF::R_AARCH64_ABS64, 64,
                                       make<FragmentRef>(*G, 0), 0);
    getGOT()->addRelocation(r);
    r->modifyRelocationFragmentRef(PLTFragRef);

    recordGOT(SymInfo, G);
    SymInfo->setReserved(SymInfo->reserved() | Relocator::ReserveGOT);
  }
  return true;
}

void AArch64LDBackend::setupStaticTCBForTLSSupport() {
  if (!getConfig().isStaticLink())
    return;
  const uint32_t WordSize = 0x8;
  auto OptFirstTLSSegVirtualAddr =
      getRelocator()->getFirstTLSSegmentVirtualAddr();
  auto OptMaxTLSSegAlignment = getRelocator()->getMaxTLSSegmentAlign();
  if (!OptFirstTLSSegVirtualAddr || !OptMaxTLSSegAlignment)
    return;
  auto FirstTLSSegVirtualAddr = OptFirstTLSSegVirtualAddr.value();
  auto MaxTLSSegAlignment = OptMaxTLSSegAlignment.value();
  StaticTCBSize +=
      ((FirstTLSSegVirtualAddr - 2 * WordSize) & (MaxTLSSegAlignment - 1));
}

void AArch64LDBackend::doPostLayout() {
  // Setup TCB for static TLS support
  setupStaticTCBForTLSSupport();

  GNULDBackend::doPostLayout();
}

void AArch64LDBackend::setOptions() {
  bool LinkerScriptHasSectionsCommand =
      getModule().getScript().getLinkerScriptHasSectionsCommand();
  // If we are not using linker scripts, lets start by setting that
  // we need ehframe header.
  if (!LinkerScriptHasSectionsCommand) {
    getConfig().getOptions().setEhFrameHdr(true);
    return;
  }
  // If size of headers is specified in the linker script, and since we load the
  // program headers lets set ehframehdr may be needed.
  if (getModule().getScript().hasSizeOfHeader())
    getConfig().getOptions().setEhFrameHdr(true);
  return;
}

bool AArch64LDBackend::ltoCallExternalAssembler(
    const std::string &Input, std::string RelocModel,
    const std::string &Output) {
  bool TraceLTO = getConfig().getOptions().traceLTO();

  // Invoke assembler.
  std::string assembler = "clang";
  std::vector<StringRef> AssemblerArgs;

  llvm::ErrorOr<std::string> AssemblerPath =
      llvm::sys::findProgramByName(assembler);
  if (!AssemblerPath) {
    // Look for the assembler within the folder where the linker is
    std::string apath = getConfig().getOptions().getLinkerPath();
    apath += "/" + assembler;
    if (!llvm::sys::fs::exists(apath))
      return false;
    else
      AssemblerPath = apath;
  }
  std::string cpu = "-mcpu=" + getConfig().getTargetOptions().getTargetCPU();
  AssemblerArgs.push_back(AssemblerPath->c_str());
  AssemblerArgs.push_back("-cc1as");
  AssemblerArgs.push_back("-triple");
  AssemblerArgs.push_back("aarch64--linux-gnu");
  AssemblerArgs.push_back("-filetype");
  AssemblerArgs.push_back("obj");
  AssemblerArgs.push_back("-target-cpu");
  AssemblerArgs.push_back("generic");
  AssemblerArgs.push_back("-mrelax-all");

  if (!RelocModel.empty()) {
    AssemblerArgs.push_back("-mrelocation-model");
    AssemblerArgs.push_back(RelocModel.c_str());
  }

  // Do target feature
  std::vector<llvm::StringRef> FeatureStrings;
  if (getConfig().getOptions().codegenOpts()) {
    for (auto ai : getConfig().getOptions().getCodeGenOptionRange()) {
      if (ai.compare(0, 7, "-mattr=") != 0)
        continue;

      llvm::StringRef feature = Saver.save(ai.substr(7));
      FeatureStrings.push_back(feature);
      AssemblerArgs.push_back("-target-feature");
      AssemblerArgs.push_back(feature.data());
    }
  }

  AssemblerArgs.push_back(Input.c_str());
  AssemblerArgs.push_back("-o");
  AssemblerArgs.push_back(Output.c_str());

  if (TraceLTO) {
    std::stringstream ss;
    for (auto s : AssemblerArgs) {
      if (s.data())
        ss << s.data() << " ";
    }
    getConfig().raise(Diag::process_launch) << ss.str();
  }

  return !llvm::sys::ExecuteAndWait(AssemblerPath->c_str(), AssemblerArgs);
}

// Create GOT entry.
AArch64GOT *AArch64LDBackend::createGOT(GOT::GOTType Type, ResolveInfo *Symbol,
                                        bool SkipPLTRef) {

  traceGOTCreation(Type, Symbol);
  // If we are creating a GOT, always create a .got.plt.
  if (!getGOTPLT()->hasFragments()) {
    // TODO: This should be GOT0, not GOTPLT0.
    LDSymbol *Dynamic = getModule().getNamePool().findSymbol("_DYNAMIC");
    AArch64GOTPLT0::Create(getGOTPLT(),
                           Dynamic ? Dynamic->getResolveInfo() : nullptr);
  }

  AArch64GOT *GOTEntry = nullptr;
  bool GOT = true;
  switch (Type) {
  case GOT::Regular:
    GOTEntry = AArch64GOT::Create(getGOT(), Symbol);
    break;
  case GOT::GOTPLT0:
    GOTEntry =
        llvm::dyn_cast<AArch64GOT>(*getGOTPLT()->getFragmentList().begin());
    GOT = false;
    break;
  case GOT::GOTPLTN: {
    // If the symbol is IRELATIVE, the PLT slot contains the relative symbol
    // value. No need to fill the GOT slot with PLT0.
    // TODO: PLT0 seems to get created even with -znow.
    Fragment *PLT0 =
        SkipPLTRef ? nullptr : *getPLT()->getFragmentList().begin();
    GOTEntry = AArch64GOTPLTN::Create(getGOTPLT(), Symbol, PLT0);
    GOT = false;
    break;
  }
  // It seems, there are no global TLS GOT slots on aarch64.
  case GOT::TLS_DESC:
    GOTEntry = AArch64TLSDESCGOT::Create(getGOTPLT(), Symbol);
    break;
  case GOT::TLS_IE:
    GOTEntry = AArch64IEGOT::Create(getGOT(), Symbol);
    break;
  default:
    assert(0);
    break;
  }
  if (Symbol) {
    if (GOT) {
      reportErrorIfGOTIsDiscarded(Symbol);
      recordGOT(Symbol, GOTEntry);
    } else {
      reportErrorIfGOTPLTIsDiscarded(Symbol);
      recordGOTPLT(Symbol, GOTEntry);
    }
  }
  return GOTEntry;
}

// Record GOT entry.
void AArch64LDBackend::recordGOT(ResolveInfo *Symbol, AArch64GOT *GOTEntry) {
  GOTEntries[Symbol] = GOTEntry;
}

// Record GOTPLT entry.
void AArch64LDBackend::recordGOTPLT(ResolveInfo *Symbol, AArch64GOT *GOTEntry) {
  GOTPLTEntries[Symbol] = GOTEntry;
}

// Find an entry in the GOT.
AArch64GOT *AArch64LDBackend::findEntryInGOT(ResolveInfo *Symbol) const {
  auto Entry = GOTEntries.find(Symbol);
  if (Entry == GOTEntries.end())
    return nullptr;
  return Entry->second;
}

// Create PLT entry.
AArch64PLT *AArch64LDBackend::createPLT(ResolveInfo *Symbol, bool IsIRelative) {
  // If there is no entries GOTPLT and PLT, we dont have a PLT0.
  tracePLTCreation(Symbol);

  reportErrorIfPLTIsDiscarded(Symbol);

  if (!getPLT()->hasFragments()) {
    AArch64PLT0::Create(*getModule().getIRBuilder(),
                        createGOT(GOT::GOTPLT0, nullptr), getPLT(), nullptr);
  }
  AArch64PLT *PLTEntry = AArch64PLTN::Create(
      *getModule().getIRBuilder(), createGOT(GOT::GOTPLTN, Symbol, IsIRelative),
      getPLT(), Symbol);
  // init the corresponding rel entry in .rela.plt
  Relocation &PLTRelocation = *getRelaPLT()->createOneReloc();
  PLTRelocation.setType(IsIRelative ? llvm::ELF::R_AARCH64_IRELATIVE
                                    : llvm::ELF::R_AARCH64_JUMP_SLOT);
  PLTRelocation.setTargetRef(make<FragmentRef>(*PLTEntry->getGOT(), 0));
  if (IsIRelative)
    PLTEntry->getGOT()->setValueType(GOT::SymbolValue);
  PLTRelocation.setSymInfo(Symbol);
  if (Symbol)
    recordPLT(Symbol, PLTEntry);
  return PLTEntry;
}

// Record GOT entry.
void AArch64LDBackend::recordPLT(ResolveInfo *Symbol, AArch64PLT *PLTEntry) {
  PLTEntries[Symbol] = PLTEntry;
}

Relocation *AArch64LDBackend::findRelativeReloc(const Relocation *Reloc) const {
  return RelativeRelocMap.lookup(Reloc);
}

Stub *AArch64LDBackend::getBranchIslandStub(Relocation *, int64_t) const {
  return *getStubFactory()->getAllStubs().cbegin();
}

int64_t AArch64LDBackend::getPLTAddr(ResolveInfo *Info) const {
  AArch64PLT *entry = findEntryInPLT(Info);
  assert(entry && "Requested PLT address for an unreserved slot");
  return entry->getAddr(getConfig().getDiagEngine());
}

// Find an entry in the GOT.
AArch64PLT *AArch64LDBackend::findEntryInPLT(ResolveInfo *Symbol) const {
  auto Entry = PLTEntries.find(Symbol);
  if (Entry == PLTEntries.end())
    return nullptr;
  return Entry->second;
}

void AArch64LDBackend::createGNUPropertySection(bool Force) {
  if (!getConfig().getOptions().hasForceBTI() &&
      !getConfig().getOptions().hasForcePACPLT() && !Force)
    return;
  if (getGNUPropertySection())
    return;
  ELFSection *Section = getModule().createInternalSection(
      Module::InternalInputType::Sections, LinkerSectionKind::Internal,
      ".note.gnu.property", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC, 1);
  setGNUPropertySection(Section);
  GNUPropertyFragment = eld::make<AArch64NoteGNUPropertyFragment>(Section);
  Section->addFragmentAndUpdateSize(GNUPropertyFragment);
  Section->setWanted(true);
}

bool AArch64LDBackend::readSection(InputFile &Input, ELFSection *S) {
  // We need break them down to individual entry
  if (S->getKind() == LinkerSectionKind::GNUProperty) {
    // Force create GNU property section
    createGNUPropertySection(true);
    S->setWanted(true);
    uint32_t Features = 0;
    if (!readGNUProperty<llvm::object::ELF64LE>(Input, S, Features))
      return false;
    saveFeatures(Input, Features);
    return true;
  }
  if (S->getType() == llvm::ELF::SHT_AARCH64_ATTRIBUTES) {
    createGNUPropertySection(true);
    uint32_t Features = 0;
    readBuildAttributes(Input, S, Features);
    saveFeatures(Input, Features);
    // Do not copy this section. The features go into the GNU note,
    // and multiple copies pasted together cannot be read.
    S->setKind(LinkerSectionKind::Ignore);
    return true;
  }
  return GNULDBackend::readSection(Input, S);
}

// A file can have a GNU note, .ARM.attributes or both.
// If it has both we keep only the common features.
void AArch64LDBackend::saveFeatures(InputFile &Input, uint32_t Features) {
  auto Iter = GNUPropertyFeaturesByInput.find(&Input);
  if (Iter != GNUPropertyFeaturesByInput.end())
    Features &= Iter->second;
  GNUPropertyFeaturesByInput[&Input] = Features;
  GNUPropertyFragment->updateInfo(Features);
}

void AArch64LDBackend::readBuildAttributes(InputFile &Input, ELFSection *S,
                                           uint32_t &Features) {
  llvm::StringRef Contents = Input.getSlice(S->getOffset(), S->getSize());
  llvm::AArch64AttributeParser Parser;
  if (llvm::Error E = Parser.parse(llvm::arrayRefFromStringRef(Contents),
                                   llvm::endianness::little)) {
    getConfig().raise(Diag::warn_attribute_parse_fail)
        << Input.getInput()->decoratedPath() << S->getName()
        << llvm::toString(std::move(E));
    return;
  }
  Features = llvm::extractBuildAttributesSubsections(Parser).AndFeatures;
}

bool AArch64LDBackend::DoesOverrideMerge(ELFSection *Section) const {
  if (Section->getKind() == LinkerSectionKind::Internal)
    return false;
  if (Section->getName() == ".note.gnu.property")
    return true;
  return false;
}

ELFSection *AArch64LDBackend::mergeSection(ELFSection *S) {
  if (S->getName() == ".note.gnu.property")
    return getGNUPropertySection();
  return nullptr;
}

// Read .note.gnu.property and extract features for pointer authentication.
template <class ELFT>
bool AArch64LDBackend::readGNUProperty(InputFile &Input, ELFSection *S,
                                       uint32_t &Features) {
  using Elf_Nhdr = typename ELFT::Nhdr;
  using Elf_Note = typename ELFT::Note;

  llvm::StringRef Contents = Input.getSlice(S->getOffset(), S->getSize());
  llvm::ArrayRef<uint8_t> data =
      llvm::ArrayRef((const uint8_t *)Contents.data(), Contents.size());
  auto ReportFatal = [&](const char *Msg) {
    getConfig().raise(Diag::gnu_property_read_error)
        << Input.getInput()->decoratedPath() << Msg;
  };
  while (!data.empty()) {
    // Read one NOTE record.
    auto *nhdr = reinterpret_cast<const Elf_Nhdr *>(data.data());
    if (data.size() < sizeof(Elf_Nhdr) ||
        data.size() < nhdr->getSize(S->getAddrAlign())) {
      ReportFatal("data is too short");
      return false;
    }

    Elf_Note note(*nhdr);
    if (nhdr->n_type != llvm::ELF::NT_GNU_PROPERTY_TYPE_0 ||
        note.getName() != "GNU") {
      data = data.slice(nhdr->getSize(S->getAddrAlign()));
      continue;
    }

    uint32_t FeatureAndType = llvm::ELF::GNU_PROPERTY_AARCH64_FEATURE_1_AND;

    // Read a body of a NOTE record, which consists of type-length-value fields.
    ArrayRef<uint8_t> desc = note.getDesc(S->getAddrAlign());
    while (!desc.empty()) {
      if (desc.size() < 8) {
        ReportFatal("program property is too short");
        return false;
      }
      uint32_t type =
          llvm::support::endian::read32<ELFT::Endianness>(desc.data());
      uint32_t size =
          llvm::support::endian::read32<ELFT::Endianness>(desc.data() + 4);
      desc = desc.slice(8);
      if (desc.size() < size) {
        ReportFatal("program property is too short");
        return false;
      }

      if (type == FeatureAndType) {
        // We found a FEATURE_1_AND field. There may be more than one of these
        // in a .note.gnu.property section, for a relocatable object we
        // accumulate the bits set.
        if (size < 4) {
          ReportFatal("FEATURE_1_AND entry is too short");
          return false;
        }
        Features |=
            llvm::support::endian::read32<ELFT::Endianness>(desc.data());
      }

      // Padding is present in the note descriptor, if necessary.
      desc = desc.slice(alignTo<(ELFT::Is64Bits ? 8 : 4)>(size));
    }
    // Go to next NOTE record to look for more FEATURE_1_AND descriptions.
    data = data.slice(nhdr->getSize(S->getAddrAlign()));
  }
  return true;
}

void AArch64LDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

namespace eld {

//===----------------------------------------------------------------------===//
//  createAArch64LDBackend - the help function to create corresponding
//  AArch64LDBackend
//===----------------------------------------------------------------------===//
GNULDBackend *createAArch64LDBackend(LinkerConfig &Config, Module &LinkModule) {
  if (Config.getTargetOptions().getTriple().isOSLinux())
    return make<AArch64LDBackend>(Config, LinkModule,
                                  make<AArch64LinuxInfo>(Config));
  return make<AArch64LDBackend>(Config, LinkModule, make<AArch64Info>(Config));
}

uint64_t AArch64LDBackend::StaticTCBSize = 0x10;

} // namespace eld

//===----------------------------------------------------------------------===//
// Force static initialization.
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeAArch64LDBackend() {
  // Register the linker backend
  eld::TargetRegistry::RegisterGNULDBackend(TheAArch64Target,
                                            createAArch64LDBackend);
}

namespace eld {
template bool AArch64LDBackend::readGNUProperty<llvm::object::ELF64LE>(
    InputFile &Input, ELFSection *S, uint32_t &Features);
}
