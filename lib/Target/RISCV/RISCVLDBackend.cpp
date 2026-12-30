//===- RISCVLDBackend.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "RISCVLDBackend.h"
#include "RISCV.h"
#include "RISCVAttributeFragment.h"
#include "RISCVGOT.h"
#include "RISCVILUT.h"
#include "RISCVLLVMExtern.h"
#include "RISCVPLT.h"
#include "RISCVRelaxationStats.h"
#include "RISCVRelocationHelper.h"
#include "RISCVRelocationInternal.h"
#include "RISCVRelocator.h"
#include "RISCVStandaloneInfo.h"
#include "RISCVTableJump.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Fragment/FillFragment.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Fragment/Stub.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Object/OutputSectionEntry.h"
#include "eld/Object/RuleContainer.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/Relocation.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Support/Utils.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Casting.h"
#include <optional>
#include <string>

using namespace eld;
using namespace llvm;

//===----------------------------------------------------------------------===//
// RISCVLDBackend
//===----------------------------------------------------------------------===//
RISCVLDBackend::RISCVLDBackend(LinkerConfig &Config, eld::Module &LinkModule,
                               RISCVInfo *TargetDetails)
    : GNULDBackend(Config, LinkModule, TargetDetails) {}

RISCVLDBackend::~RISCVLDBackend() = default;

bool RISCVLDBackend::initRelocator() {
  if (nullptr == TargetRelocator)
    TargetRelocator = make<RISCVRelocator>(*this, getConfig(), getModule());
  return true;
}

Relocator *RISCVLDBackend::getRelocator() const {
  assert(nullptr != TargetRelocator);
  return TargetRelocator;
}

Relocation::Address RISCVLDBackend::getSymbolValuePLT(const Relocation &R) {
  ResolveInfo *rsym = R.getSymInfo();
  if (rsym && (rsym->reserved() & Relocator::ReservePLT)) {
    if (const Fragment *S = findEntryInPLT(rsym))
      return S->getAddr(getConfig().getDiagEngine());
  }
  return getRelocator()->getSymValue(&R);
}

Relocation::Address RISCVLDBackend::getSymbolValuePLT(ResolveInfo &Sym) {
  if (Sym.reserved() & Relocator::ReservePLT) {
    if (const Fragment *S = findEntryInPLT(&Sym))
      return S->getAddr(getConfig().getDiagEngine());
  }

  if (const LDSymbol *Out = Sym.getOutputSymbol())
    return Out->getValue();
  return Sym.getValue();
}

Relocation::Type RISCVLDBackend::getCopyRelType() const {
  return llvm::ELF::R_RISCV_COPY;
}

void RISCVLDBackend::initDynamicSections(InputFile &InputFile) {
  bool Is32 = getConfig().getTargetOptions().is32Bits();
  uint32_t Align = Is32 ? 4 : 8;
  GNULDBackend::initDynamicSections(
      InputFile, {llvm::ELF::SHT_RELA, Align, Align, Align, Is32 ? 4u : 16u});
}

void RISCVLDBackend::initTargetSections(ObjectBuilder &Builder) {
  ELFSection *Section = getModule().createInternalSection(
      Module::InternalInputType::Attributes, LinkerSectionKind::Internal,
      ".riscv.attributes", llvm::ELF::SHT_RISCV_ATTRIBUTES, 0, 1);
  setRISCVAttributeSection(Section);
  AttributeFragment = make<RISCVAttributeFragment>(Section);
  Section->addFragment(AttributeFragment);
  LayoutInfo *LayoutInfo = getModule().getLayoutInfo();
  if (LayoutInfo)
    LayoutInfo->recordFragment(Section->getInputFile(), Section,
                               AttributeFragment);
  if (getConfig().isLinkPartial())
    return;

  if (getConfig().getOptions().getRISCVRelaxTbljal()) {
    TableJumpSection = getModule().createInternalSection(
        Module::InternalInputType::TableJump, LinkerSectionKind::Internal,
        ".riscv.jvt", llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC,
        /*Align=*/64);
    TableJumpFragment =
        make<RISCVTableJumpFragment>(*this, getConfig(), TableJumpSection);
    TableJumpSection->addFragmentAndUpdateSize(TableJumpFragment);
    if (LayoutInfo)
      LayoutInfo->recordFragment(TableJumpSection->getInputFile(),
                                 TableJumpSection, TableJumpFragment);
  }

  if (getConfig().getOptions().getRISCVRelaxIlut() &&
      getConfig().getTargetOptions().is32Bits()) {
    ILUTSection = getModule().createInternalSection(
        Module::InternalInputType::ILUT, LinkerSectionKind::Internal,
        ".riscv.ilut", llvm::ELF::SHT_PROGBITS,
        llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Align=*/64);
    ILUTFragment = make<RISCVILUTFragment>(*this, ILUTSection);
    ILUTSection->addFragmentAndUpdateSize(ILUTFragment);
    if (layoutInfo)
      layoutInfo->recordFragment(ILUTSection->getInputFile(), ILUTSection,
                                 ILUTFragment);
  }
}

void RISCVLDBackend::initTargetSymbols() {
  if (getConfig().isLinkPartial())
    return;

  if (TableJumpFragment) {
    // The __jvt_base$ symbol contains the Zcmt/Xqccmt jump table base address.
    std::string JvtName = "__jvt_base$";
    JumpVectorTableBaseSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                getModule().getInternalInput(
                    Module::InternalInputType::TableJump),
                JvtName, ResolveInfo::Object, ResolveInfo::Define,
                ResolveInfo::Global,
                /*Size=*/0x0, /*Value=*/0x0,
                make<FragmentRef>(*TableJumpFragment, 0x0),
                ResolveInfo::Hidden);
    if (JumpVectorTableBaseSymbol)
      JumpVectorTableBaseSymbol->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(JvtName))
      getConfig().raise(Diag::target_specific_symbol) << JvtName;

    // We put a data marker symbol at the start of the `.riscv.jvt` section to
    // mark it correctly. Use addSymbol directly (not
    // addLinkerInternalLocalSymbol) so addSymbolsToOutput() adds it to
    // Module::Symbols exactly once.
    std::string JvtMarkerName = "$d";
    getModule().getIRBuilder()->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
        getModule().getInternalInput(Module::InternalInputType::TableJump),
        JvtMarkerName, ResolveInfo::NoType, ResolveInfo::Define,
        ResolveInfo::Local, /*Size=*/0, /*Value=*/0,
        make<FragmentRef>(*TableJumpFragment, 0x0), ResolveInfo::Default);
  }

  if (ILUTFragment) {
    std::string IlutName = "__ilut_base$";
    ILUTBaseSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::InternalInputType::ILUT),
                IlutName, ResolveInfo::Object, ResolveInfo::Define,
                ResolveInfo::Global, /*Size=*/0, /*Value=*/0,
                make<FragmentRef>(*ILUTFragment, 0), ResolveInfo::Hidden);
    if (ILUTBaseSymbol)
      ILUTBaseSymbol->setShouldIgnore(false);

    // The ILUT payload contains executable instructions. Mark the start of
    // `.riscv.ilut` so disassemblers recognize the copied entries as code.
    std::string IlutMarkerName = "$x";
    getModule().getIRBuilder()->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
        getModule().getInternalInput(Module::InternalInputType::ILUT),
        IlutMarkerName, ResolveInfo::NoType, ResolveInfo::Define,
        ResolveInfo::Local, /*Size=*/0, /*Value=*/0,
        make<FragmentRef>(*ILUTFragment, 0x0), ResolveInfo::Default);

    // PIC code can derive qc.itdec from the difference between this address
    // and __ilut_base$, divided by the eight-byte double-entry slot size.
    std::string DeEndName = "__ilut_de_end$";
    ILUTDoubleEntryEndSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                getModule().getInternalInput(Module::InternalInputType::ILUT),
                DeEndName, ResolveInfo::NoType, ResolveInfo::Define,
                ResolveInfo::Global, /*Size=*/0, /*Value=*/0,
                make<FragmentRef>(*ILUTFragment, 0), ResolveInfo::Hidden);
    if (ILUTDoubleEntryEndSymbol)
      ILUTDoubleEntryEndSymbol->setShouldIgnore(false);
  }

  if (getModule().getScript().getLinkerScriptHasSectionsCommand()) {
    GlobalPointerSymbol =
        getModule().getNamePool().findSymbol("__global_pointer$");
    return;
  }
  std::string SymbolName = "__global_pointer$";
  GlobalPointerSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), SymbolName,
              ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null(), ResolveInfo::Hidden);
  if (GlobalPointerSymbol)
    GlobalPointerSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
}

void RISCVLDBackend::initILUT() {
  if (ILUTInitialized || !ILUTFragment)
    return;

  if (ILUTSection && (ILUTSection->isIgnore() || ILUTSection->isDiscard())) {
    ILUTSection->setSize(0);
    ILUTInitialized = true;
    return;
  }

  llvm::DenseSet<const ELFSection *> Visited;
  llvm::DenseSet<const Relocation *> SeenRelocations;
  std::vector<ELFSection *> CodeSections;
  std::vector<const Relocation *> CodeRelocations;
  auto ScanOutput = [&](OutputSectionEntry *O) {
    if (!O || !O->getSection() || !O->getSection()->isCode())
      return;
    for (RuleContainer *R : *O) {
      ELFSection *Code = R->getSection();
      if (!Code || Code == ILUTSection || !Code->isCode() || Code->isIgnore() ||
          Code->isDiscard())
        continue;
      for (const Relocation *Reloc : Code->getRelocations())
        if (SeenRelocations.insert(Reloc).second)
          CodeRelocations.push_back(Reloc);
      for (ELFSection *InputCode : R->getMatchedInputSections()) {
        if (!InputCode || !InputCode->isCode())
          continue;
        for (const Relocation *Reloc : InputCode->getRelocations())
          if (SeenRelocations.insert(Reloc).second)
            CodeRelocations.push_back(Reloc);
      }
      if (Visited.insert(Code).second)
        CodeSections.push_back(Code);
    }
  };

  // sectionMap owns the complete set of output sections, including sections
  // created by the linker. Walking it once avoids rescanning outputs reached
  // through both module input sections and the script map.
  for (OutputSectionEntry *O : getModule().getScript().getSectionMap())
    ScanOutput(O);
  // Relocations can target a different RegionFragmentEx or input section.
  // Collect every direct target before selecting any paired payloads so a
  // branch into the second instruction prevents that occurrence being packed.
  RISCVILUTFragment::RelocationIndex RelocationIndex;
  for (const Relocation *Reloc : CodeRelocations) {
    if (!Reloc || !Reloc->getTargetRef() ||
        !Reloc->getTargetRef()->getFragment())
      continue;
    RelocationIndex[Reloc->getTargetRef()->getFragment()]
                   [Reloc->getTargetRef()->getOffset()]
                       .push_back(Reloc);
  }
  for (ELFSection *Code : CodeSections)
    ILUTFragment->collectBranchTargets(*Code, RelocationIndex);
  ILUTFragment->scanCodeSections(CodeSections, RelocationIndex);
  ILUTFragment->finalizeContents();
  if (ILUTSection)
    ILUTSection->setSize(ILUTFragment->getSize());
  if (ILUTBaseSymbol)
    ILUTBaseSymbol->setSize(ILUTFragment->getSize());
  if (ILUTDoubleEntryEndSymbol)
    ILUTDoubleEntryEndSymbol->getFragRef()->setOffset(ILUTFragment->getDEC() *
                                                      8);
  ILUTInitialized = true;
}

void RISCVLDBackend::initTableJump() {
  if (TableJumpInitialized || !TableJumpFragment)
    return;

  // If the jump-table section is discarded by linker script rules, do not
  // generate entries and do not relax calls to table-jump instructions.
  if (TableJumpSection &&
      (TableJumpSection->isIgnore() || TableJumpSection->isDiscard())) {
    TableJumpSection->setSize(0);
    TableJumpInitialized = true;
    return;
  }

  llvm::DenseSet<const ELFSection *> Visited;
  for (auto &Input : getModule().getObjectList()) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(Input);
    if (!ObjFile)
      continue;
    for (auto &Rs : ObjFile->getRelocationSections()) {
      if (Rs->isIgnore() || Rs->isDiscard())
        continue;
      ELFSection *Linked = Rs->getLink();
      if (!Linked || !Linked->isCode())
        continue;
      if (!Visited.insert(Linked).second)
        continue;
      TableJumpFragment->scanTableJumpEntries(*Linked);
    }
  }

  TableJumpFragment->finalizeContents();
  // finalizeContents() computes the fragment size, which must be propagated to
  // the owning section for layout.
  if (TableJumpSection)
    TableJumpSection->setSize(TableJumpFragment->getSize());
  if (JumpVectorTableBaseSymbol)
    JumpVectorTableBaseSymbol->setSize(TableJumpFragment->getSize());
  TableJumpInitialized = true;
}

bool RISCVLDBackend::initBRIslandFactory() { return true; }

bool RISCVLDBackend::initStubFactory() { return true; }

bool RISCVLDBackend::readSection(InputFile &LinkInput, ELFSection *S) {
  eld::LayoutInfo *LayoutInfo = getModule().getLayoutInfo();
  if (S->isCode()) {
    const char *Buf = LinkInput.getCopyForWrite(S->getOffset(), S->getSize());
    eld::RegionFragmentEx *F =
        make<RegionFragmentEx>(Buf, S->getSize(), S, S->getAddrAlign());
    S->addFragment(F);
    if (LayoutInfo)
      LayoutInfo->recordFragment(&LinkInput, S, F);
    return true;
  }
  return GNULDBackend::readSection(LinkInput, S);
}

bool RISCVLDBackend::DoesOverrideMerge(ELFSection *RelocSection) const {
  if (RelocSection->getKind() == LinkerSectionKind::Internal)
    return false;
  if (RelocSection->getType() == llvm::ELF::SHT_RISCV_ATTRIBUTES)
    return true;
  return false;
}

ELFSection *RISCVLDBackend::mergeSection(ELFSection *S) {
  if (S->getType() == llvm::ELF::SHT_RISCV_ATTRIBUTES) {
    RegionFragment *R = llvm::dyn_cast<RegionFragment>(S->getFrontFragment());
    if (R)
      AttributeFragment->updateInfo(
          R->getRegion(), R->getOwningSection()->getInputFile(),
          getConfig().getDiagEngine(), getConfig().showAttributeMixWarnings());
    S->setKind(LinkerSectionKind::Discard);
    return getRISCVAttributeSection();
  }
  return nullptr;
}

void RISCVLDBackend::relaxDeleteBytes(StringRef Name, RegionFragmentEx &Region,
                                      Relocation *Reloc, uint64_t Offset,
                                      unsigned NumBytes, uint32_t NopBytes) {
  auto &Section = *Region.getOwningSection();
  // Compute before adding the edit: matches the offset eager deletion
  // would have already applied by this point.
  uint32_t ReportedOffset = Region.mapOffset(Offset);
  Region.recordDelete(Reloc, Offset, NumBytes, NopBytes);
  FragmentsWithPendingRelaxEdits.insert(&Region);
  const ResolveInfo *Sym = Reloc->getSymInfo();
  if (getModule().getPrinter()->isVerbose())
    getConfig().raise(Diag::deleting_instructions)
        << Name << NumBytes
        << (Sym ? Sym->getDecoratedName(
                      getConfig().getOptions().shouldDemangle())
                : std::string())
        << Section.getName() << llvm::utohexstr(ReportedOffset, true)
        << Section.getInputFile()->getInput()->decoratedPath();
  recordRelaxationStats(Section, NumBytes, 0);
}

void RISCVLDBackend::reportMissedRelaxation(StringRef Name,
                                            RegionFragmentEx &Region,
                                            uint64_t Offset, unsigned NumBytes,
                                            const ResolveInfo *Sym) {
  auto &Section = *Region.getOwningSection();
  if (getModule().getPrinter()->isVerbose())
    getConfig().raise(Diag::not_relaxed)
        << Name << NumBytes
        << Sym->getDecoratedName(getConfig().getOptions().shouldDemangle())
        << Section.getName() << llvm::utohexstr(Region.mapOffset(Offset), true)
        << Section.getInputFile()->getInput()->decoratedPath();
  recordRelaxationStats(Section, 0, NumBytes);
}

// Select the matching JVT entry lookup for rd.
// x0 uses the jump-only table instruction.
// x1 uses the normal link-register table instruction.
// x5 is Xqccmt-only and uses bit 0 in the JVT entry to request t0 as link.
// Returns the table entry index, or -1 when this relocation is not eligible.
static int
getTableJumpEntryIndex(const RISCVTableJumpFragment &TableJumpFragment,
                       const ResolveInfo *Sym, unsigned Rd) {
  if (Rd == 0)
    return TableJumpFragment.getCMJTEntryIndex(Sym);
  if (Rd == 1 || Rd == 5)
    return TableJumpFragment.getCMJALTEntryIndex(Sym, Rd);
  return -1;
}

static void applyTableJumpRelaxation(Relocation *Reloc,
                                     RegionFragmentEx &Region, uint64_t Offset,
                                     unsigned EntryIndex) {
  uint16_t TblJump = static_cast<uint16_t>(0xA002 | (EntryIndex << 2));
  Region.replaceInstruction(Offset, Reloc,
                            reinterpret_cast<uint8_t *>(&TblJump), 2);
  Reloc->setTargetData(TblJump);
  Reloc->setType(eld::ELF::riscv::internal::R_RISCV_TBJAL);
}

bool RISCVLDBackend::doRelaxationCall(Relocation *Reloc) {
  /* Three similar relaxations can be applied here, in order of preference:
   * -- auipc;jalr -> c.j/c.jal (saves 6 bytes)
   * -- auipc;jalr -> jal (saves 4 bytes)
   * -- auipc;jalr -> qc.e.j/qc.e.jal (saves 2 bytes) (Xqci only)
   */

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return true;

  Relocator::DWord S = getSymbolValuePLT(*Reloc);
  Relocator::DWord A = Reloc->getAddend();
  Relocator::DWord P = Reloc->place(getModule(), getConfig());
  Relocator::DWord X = S + A - P;

  uint64_t offset = Reloc->getTargetRef()->getOffset();

  // extract the next instruction
  uint32_t jalr_instr;
  Reloc->getTargetRef()->memcpy(&jalr_instr, sizeof(uint32_t), 4);

  // double check if the next instruction is jal
  if ((jalr_instr & 0x7F) != 0x67)
    return false;

  unsigned rd = (jalr_instr >> 7) & 0x1fu;

  // For `C.J`/`C.JAL`, we have to have C relaxations enabled,
  // and be within 12 bits, and have a destination of `x0` or `ra`
  bool CanRelaxCJ =
      getConfig().getOptions().getRISCVRelax() &&
      getConfig().getOptions().getRISCVRelaxToC() && isInt<12>(X) &&
      (rd == 0 || (rd == 1 && getConfig().getTargetOptions().is32Bits()));

  // For `JAL`, the offset needs to be 21 bits.
  bool CanRelaxJal =
      getConfig().getOptions().getRISCVRelax() && llvm::isInt<21>(X);

  // For `QC.E.J` and `QC.E.JAL`, we have to have xqci relaxations enabled,
  // and be on 32-bit, and the destination must be either `x0` or `ra`.
  bool CanRelaxXqci = getConfig().getOptions().getRISCVRelax() &&
                      getConfig().getTargetOptions().is32Bits() &&
                      getConfig().getOptions().getRISCVRelaxXqci();
  bool CanRelaxQcEJ = CanRelaxXqci && (rd == 0 || rd == 1);

  const char *MsgC = (rd == 1) ? "RISCV_CALL_JAL" : "RISCV_CALL_J";
  if (CanRelaxCJ) {
    uint16_t c_j = (rd == 1) ? 0x2001u : 0xa001;

    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::relax_to_compress)
          << MsgC
          << llvm::utohexstr(Reloc->getTarget(), true, 8) + "," +
                 llvm::utohexstr(jalr_instr, true, 8)
          << llvm::utohexstr(c_j, true, 4) << Reloc->getSymInfo()->getNameData()
          << region->getOwningSection()->getName()
          << llvm::utohexstr(region->mapOffset(offset))
          << region->getOwningSection()
                 ->getInputFile()
                 ->getInput()
                 ->decoratedPath();

    relaxDeleteBytes("RISCV_CALL_C", *region, Reloc, offset + 2, 6);
    region->attachDecision(Reloc, llvm::ELF::R_RISCV_RVC_JUMP, c_j, offset, 2);
    CallRelaxRecords.push_back({Reloc, region, RelaxKind::CallToCJ});

    return true;
  }

  if (getConfig().getOptions().getRISCVRelaxTbljal() && TableJumpFragment &&
      TableJumpFragment->getSize() && TableJumpSection &&
      !TableJumpSection->isIgnore() && !TableJumpSection->isDiscard()) {
    int EntryIndex =
        getTableJumpEntryIndex(*TableJumpFragment, Reloc->getSymInfo(), rd);
    // EntryIndex is the index in the JVT where the address is stored.
    // getTableJumpEntryIndex() returns a valid index [0,255] when it finds one
    // and -1 when the relocation is not applicable.
    // The JVT payload itself is written later from final symbol values, after
    // all relaxation passes have completed.
    if (EntryIndex >= 0) {
      applyTableJumpRelaxation(Reloc, *region, offset,
                               static_cast<unsigned>(EntryIndex));
      relaxDeleteBytes("RISCV_TBJAL", *region, Reloc, offset + 2, 6);
      return true;
    }
  }

  if (CanRelaxJal) {
    // Replace the instruction to JAL
    uint32_t jal = 0x6fu | rd << 7;

    // Delete the next instruction
    relaxDeleteBytes("RISCV_CALL", *region, Reloc, offset + 4, 4);
    region->attachDecision(Reloc, llvm::ELF::R_RISCV_JAL, jal, offset, 4);
    CallRelaxRecords.push_back({Reloc, region, RelaxKind::CallToJal});

    // Report missed relaxation as we could still do a `C.J`/`C.JAL`
    reportMissedRelaxation("RISCV_CALL_C", *region, offset, 2,
                           Reloc->getSymInfo());

    return true;
  }

  if (CanRelaxQcEJ) {
    uint64_t qc_e_j = (rd == 1) ? 0xc01ful : 0x401ful;
    const char *msg =
        (rd == 1) ? "R_RISCV_CALL_QC_E_JAL" : "R_RISCV_CALL_QC_E_J";

    relaxDeleteBytes(msg, *region, Reloc, offset + 6, 2);
    region->attachDecision(Reloc, ELF::riscv::internal::R_RISCV_QC_E_CALL_PLT,
                           qc_e_j, offset, 6);

    reportMissedRelaxation(msg, *region, offset, 4, Reloc->getSymInfo());

    return true;
  }

  reportMissedRelaxation("RISCV_CALL", *region, offset, 6, Reloc->getSymInfo());
  return false;
}

bool RISCVLDBackend::doRelaxationJal(Relocation *Reloc) {
  if (!getConfig().getOptions().getRISCVRelaxTbljal() || !TableJumpFragment ||
      !TableJumpFragment->getSize() || !TableJumpSection ||
      TableJumpSection->isIgnore() || TableJumpSection->isDiscard())
    return false;

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  uint64_t offset = Reloc->getTargetRef()->getOffset();
  uint32_t Jal = 0;
  Reloc->getTargetRef()->memcpy(&Jal, sizeof(Jal), 0);
  unsigned rd = (Jal >> 7) & 0x1fu;

  int EntryIndex =
      getTableJumpEntryIndex(*TableJumpFragment, Reloc->getSymInfo(), rd);
  if (EntryIndex < 0)
    return false;

  applyTableJumpRelaxation(Reloc, *region, offset,
                           static_cast<unsigned>(EntryIndex));
  relaxDeleteBytes("RISCV_TBJAL", *region, Reloc, offset + 2, 2);
  return true;
}

bool RISCVLDBackend::doRelaxationQCCall(Relocation *Reloc) {
  // This function performs the relaxation to replace QC.E.J or QC.E.JAL with
  // one of CM.JT/CM.JALT, JAL, C.J, or C.JAL.

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return true;
  uint64_t offset = Reloc->getTargetRef()->getOffset();

  // extract instruction
  uint64_t qc_e_jump = Reloc->getTarget() & 0xffffffffffff;
  unsigned rd = getQCEJumpRd(qc_e_jump);
  bool IsTailCall = rd == 0;

  Relocator::DWord S = getSymbolValuePLT(*Reloc);
  Relocator::DWord A = Reloc->getAddend();
  Relocator::DWord P = Reloc->place(getModule(), getConfig());
  Relocator::DWord X = S + A - P;

  bool DoRelax = getConfig().getOptions().getRISCVRelax();
  bool DoCompressed = getConfig().getOptions().getRISCVRelaxToC();
  bool CanRelaxXqci = getConfig().getTargetOptions().is32Bits() &&
                      getConfig().getOptions().getRISCVRelaxXqci();
  bool CanRelax = DoRelax && CanRelaxXqci && isValidQCEJumpRd(rd);
  bool CanCompress =
      CanRelax && DoCompressed && llvm::isInt<12>(X) && (rd == 0 || rd == 1);
  bool CanRelaxTbljal = CanRelax && DoCompressed &&
                        getConfig().getOptions().getRISCVRelaxTbljal() &&
                        llvm::isUInt<32>(S + A);
  bool CanRelaxJal = CanRelax && llvm::isInt<21>(X);
  auto ReportMissedQCCall = [&]() {
    reportMissedRelaxation("RISCV_QC_E_CALL", *region, offset,
                           (CanCompress || CanRelaxTbljal) ? 4 : 2,
                           Reloc->getSymInfo());
  };

  if (!CanRelax) {
    ReportMissedQCCall();
    return false;
  }

  // Prefer direct C.J/C.JAL over table-jump since both end up 2 bytes and
  // direct compression avoids the JVT entry overhead.
  if (CanCompress) {
    uint32_t compressed = IsTailCall ? 0xa001 : 0x2001;
    const char *msg = IsTailCall ? "RISCV_QC_E_J_C" : "RISCV_QC_E_JAL_C";

    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::relax_to_compress)
          << msg << llvm::utohexstr(qc_e_jump, true, 12)
          << llvm::utohexstr(compressed, true, 4)
          << Reloc->getSymInfo()->getNameData()
          << region->getOwningSection()->getName()
          << llvm::utohexstr(region->mapOffset(offset))
          << region->getOwningSection()
                 ->getInputFile()
                 ->getInput()
                 ->decoratedPath();

    relaxDeleteBytes(msg, *region, Reloc, offset + 2, 4);
    region->attachDecision(Reloc, llvm::ELF::R_RISCV_RVC_JUMP, compressed,
                           offset, 2);
    return true;
  }

  if (CanRelaxTbljal && TableJumpFragment && TableJumpFragment->getSize() &&
      TableJumpSection && !TableJumpSection->isIgnore() &&
      !TableJumpSection->isDiscard()) {
    int EntryIndex =
        getTableJumpEntryIndex(*TableJumpFragment, Reloc->getSymInfo(), rd);
    if (EntryIndex >= 0) {
      applyTableJumpRelaxation(Reloc, *region, offset,
                               static_cast<unsigned>(EntryIndex));
      relaxDeleteBytes("RISCV_TBJAL", *region, Reloc, offset + 2, 4);
      return true;
    }
  }

  if (!CanRelaxJal) {
    ReportMissedQCCall();
    return false;
  }

  // Replace the instruction to JAL
  uint32_t jal_instr = 0x6fu | rd << 7;
  // Delete the next instruction
  const char *msg = "RISCV_QC_E_JAL";
  if (IsTailCall)
    msg = "RISCV_QC_E_J";
  relaxDeleteBytes(msg, *region, Reloc, offset + 4, 2);
  region->attachDecision(Reloc, llvm::ELF::R_RISCV_JAL, jal_instr, offset, 4);

  return true;
}

bool RISCVLDBackend::doRelaxationLui(Relocation *Reloc, Relocator::DWord G) {

  /* Three types of relaxation can be applied here, in order of preference:
   * -- zero-page: LUI is deleted and the other instruction is converted to
   *    x0-relative;
   * -- GP-relative, same as above but relative to GP, not available for PIC;
   * -- compressed LUI. */

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  size_t SymbolSize = Reloc->getSymInfo()->getOutputSymbol()->getSize();
  Relocator::DWord S = getSymbolValuePLT(*Reloc);
  Relocator::DWord A = Reloc->getAddend();
  Relocator::DWord Value = S + A;
  uint64_t offset = Reloc->getTargetRef()->getOffset();
  Relocation::Type type = Reloc->getType();

  // Do not relax complete zeroes because they can be mistaken for
  // not-yet-assigned values. This applies to both zero-page relaxation and GP
  // relaxation when GP is close to zero.

  // First, try zero-page relaxation. It's the cheapest and does not need GP.
  bool CanRelaxZero = getConfig().getOptions().getRISCVRelax() &&
                      getConfig().getOptions().getRISCVZeroRelax() &&
                      llvm::isInt<12>(Value) && S != 0;

  // HI will be deleted, LO will be converted to use GP as base.
  // GP must be available and relocation must fit in 12 bits relative to GP.
  // There is no GP for shared objects.
  bool CanRelaxToGP =
      getConfig().getOptions().getRISCVRelax() &&
      getConfig().getOptions().getRISCVGPRelax() &&
      !getConfig().isSharedLibraryOrPIE() && G != 0 && S != 0 &&
      fitsInGP<12>(G, Value, frag, Reloc->targetSection(), SymbolSize);

  if (type == llvm::ELF::R_RISCV_HI20) {

    StringRef Msg;
    if (CanRelaxZero)
      Msg = "RISCV_LUI_ZERO";
    else if (CanRelaxToGP)
      Msg = "RISCV_LUI_GP";
    if (!Msg.empty()) {
      relaxDeleteBytes(Msg, *region, Reloc, offset, 4);
      // Deferred, so dropping later needs no restore.
      region->attachDecision(Reloc, llvm::ELF::R_RISCV_NONE);
      // Zero takes priority over GP (matches Msg above and the LO12 code
      // below) -- otherwise the HI and LO halves of the same relaxation
      // could disagree on which register the LO ends up using.
      if (CanRelaxZero)
        GPRelaxRecords.push_back({Reloc, Reloc, region, RelaxKind::ZeroPage});
      else
        GPRelaxRecords.push_back({Reloc, Reloc, region, RelaxKind::LuiGp});
      return true;
    }

    // If cannot delete LUI, try compression.
    // RISCV ABI is not very precise on the conditions when relaxations must be
    // applied. First, this relaxation is selected based on the type of
    // relocations, not the actual instruction. It appears only LUI can have
    // R_RISCV_HI20 relocation, but if this is not the case, this code should be
    // revisited. The ABI also specifies that the next instruction should have a
    // R_RISCV_LO12_I or R_RISCV_LO12_S relocation. However, the replacement of
    // LUI with C.LUI does not change the semantics at all, and the next
    // instruction is not changed so this requirement seems unnecessary.
    // Binutils LD 2.30 also applies this relaxation when the next instruction
    // is not one with a LO12 relocations.
    // TODO: Check if compressed instruction set is available.

    unsigned instr = Reloc->getTarget();
    unsigned rd = (instr >> 7) & 0x1fu;

    // low 12 bits are signed
    int64_t lo_imm = llvm::SignExtend64<12>(Value);

    // The signed value must fit in 6 bits and not be zero.
    int64_t hi_imm =
        (static_cast<int64_t>(Value) - lo_imm) >> 12; //  note, arithmetic shift

    // Check for the LUI instruction that does not use x0 or x2 ( these are not
    // allowed in C.LUI) and 6-bit non-zero offset.
    // hi_imm == 0 will be relaxed as zero-page.
    bool CanCompressLUI = getConfig().getOptions().getRISCVRelax() &&
                          getConfig().getOptions().getRISCVRelaxToC() &&
                          (instr & 0x00000007fu) == 0x00000037u && rd != 0 &&
                          rd != 2 && hi_imm != 0 && llvm::isInt<6>(hi_imm);
    if (CanCompressLUI) {
      // Still report missing 2-byte relaxation opportunity because we only save
      // two bytes out of four.
      reportMissedRelaxation("RISCV_LUI_GP", *region, offset, 2,
                             Reloc->getSymInfo());

      // Replace encoding and relocation type, keep the register.
      unsigned compressed = 0x6001u | rd << 7;
      Reloc->setTargetData(compressed);
      Reloc->setType(ELF::riscv::internal::R_RISCV_RVC_LUI);
      relaxDeleteBytes("RISCV_LUI_C", *region, Reloc, offset + 2, 2);
      if (getModule().getPrinter()->isVerbose())
        getConfig().raise(Diag::relax_to_compress)
            << "RISCV_LUI_C" << llvm::utohexstr(instr, true, 8)
            << llvm::utohexstr(compressed, true, 4)
            << Reloc->getSymInfo()->getNameData()
            << region->getOwningSection()->getName()
            << llvm::utohexstr(region->mapOffset(offset), true)
            << region->getOwningSection()
                   ->getInputFile()
                   ->getInput()
                   ->decoratedPath();
      return true;
    }

    // There is no GP for shared objects so do not report it as a missed
    // opportunity in that case. However, position-independent code
    // cannot have lui with absolute relocations, anyway.
    if (!getConfig().isSharedLibraryOrPIE())
      reportMissedRelaxation("RISCV_LUI_GP", *region, offset, 4,
                             Reloc->getSymInfo());
    return false;
  }

  // The remaining code deals with LO relocations.
  if (CanRelaxZero) {
    uint32_t instr = Reloc->getTarget();
    uint32_t mask = 0xF8000;
    instr = instr & ~mask; // rs = zero (x0)
    // No deletion, so a plain rewrite edit, not relaxDeleteBytes(). Type is
    // unchanged -- LO12_I/LO12_S still compute S+A, just via x0 now.
    region->recordRewrite(Reloc, offset, type, instr, 4);
    FragmentsWithPendingRelaxEdits.insert(region);
    GPRelaxRecords.push_back({Reloc, Reloc, region, RelaxKind::ZeroPage});
    return true;
  }
  if (CanRelaxToGP) {
    Relocation::Type new_type;
    switch (type) {
    case llvm::ELF::R_RISCV_LO12_I:
      new_type = ELF::riscv::internal::R_RISCV_GPREL_I;
      break;
    case llvm::ELF::R_RISCV_LO12_S:
      new_type = ELF::riscv::internal::R_RISCV_GPREL_S;
      break;
    default:
      ASSERT(0, "Unexpected relocation type for RISCV_LUI_GP");
      return false;
    }
    uint32_t instr = Reloc->getTarget();
    uint32_t mask = 0xF8000;
    instr = (instr & ~mask) | (3u << 15); // rs = gp
    // No deletion, so a plain rewrite edit, not relaxDeleteBytes().
    region->recordRewrite(Reloc, offset, new_type, instr, 4);
    FragmentsWithPendingRelaxEdits.insert(region);
    GPRelaxRecords.push_back({Reloc, Reloc, region, RelaxKind::LuiGp});
    return true;
  }
  return false;
}

bool RISCVLDBackend::doRelaxationQCELi(Relocation *Reloc, Relocator::DWord G) {
  /* Three similar relaxations can be applied here, in order of preference:
   * -- qc.e.li -> qc.li (saves 2 bytes)
   * -- qc.e.li -> addi (GP-relative) (saves 2 bytes, not available for PIC)
   */

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  Relocator::DWord S = getSymbolValuePLT(*Reloc);
  Relocator::DWord A = Reloc->getAddend();
  Relocator::DWord Value = S + A;

  uint64_t offset = Reloc->getTargetRef()->getOffset();
  size_t SymbolSize = Reloc->getSymInfo()->getOutputSymbol()->getSize();

  uint64_t instr = Reloc->getTarget();
  if ((instr & 0x00000000f07fu) != 0x1fu) {
    return false;
  }

  unsigned rd = (instr >> 7) & 0x1fu;
  if (rd == 0) {
    return false;
  }

  // These relaxations need to be enabled, and we need to be 32-bit.
  bool CanRelaxXqci = getConfig().getOptions().getRISCVRelax() &&
                      getConfig().getTargetOptions().is32Bits() &&
                      getConfig().getOptions().getRISCVRelaxXqci();

  // For qc.li, we need to have a compatible value
  bool CanRelaxQcLi = CanRelaxXqci && llvm::isInt<20>(Value);

  // For addi (gp-relative), we need to enable GP relaxations, not be PIC-code,
  // and be in range of __global_pointer$.
  bool CanRelaxGP =
      CanRelaxXqci && getConfig().getOptions().getRISCVGPRelax() &&
      !getConfig().isSharedLibraryOrPIE() && G != 0 && S != 0 &&
      fitsInGP<12>(G, Value, frag, Reloc->targetSection(), SymbolSize);

  const char *msg = "RISCV_QC_E_LI_QC_LI";
  if (CanRelaxQcLi) {
    uint32_t qc_li = 0x0000001bu | rd << 7;

    region->replaceInstruction(offset, Reloc,
                               reinterpret_cast<uint8_t *>(&qc_li), 4);
    Reloc->setTargetData(qc_li);
    Reloc->setType(ELF::riscv::internal::R_RISCV_QC_ABS20_U);
    relaxDeleteBytes(msg, *region, Reloc, offset + 4, 2);
    return true;
  }

  if (CanRelaxGP) {
    const char *msg = "RISCV_QC_E_LI_GP";
    unsigned rs = 3; // x3 = gp
    uint32_t addi = 0x00000013u | (rd << 7) | (rs << 15);

    region->replaceInstruction(offset, Reloc,
                               reinterpret_cast<uint8_t *>(&addi), 4);
    Reloc->setTargetData(addi);
    Reloc->setType(ELF::riscv::internal::R_RISCV_GPREL_I);
    relaxDeleteBytes(msg, *region, Reloc, offset + 4, 2);
    return true;
  }

  if (CanRelaxXqci)
    reportMissedRelaxation(msg, *region, offset, 2, Reloc->getSymInfo());
  return false;
}

uint64_t RISCVLDBackend::QCAccess::build48Bit(unsigned BaseReg) const {
  switch (Op) {
  case Operation::Unknown:
    return 0;
  case Operation::Lb:
    return qceitype(0x5u, 0x0u, Reg, BaseReg, 0);
  case Operation::Lbu:
    return qceitype(0x5u, 0x1u, Reg, BaseReg, 0);
  case Operation::Lh:
    return qceitype(0x5u, 0x2u, Reg, BaseReg, 0);
  case Operation::Lhu:
    return qceitype(0x5u, 0x3u, Reg, BaseReg, 0);
  case Operation::Lw:
    return qceitype(0x6u, 0x0u, Reg, BaseReg, 0);
  case Operation::Sb:
    return qcestype(0x6u, 0x1u, Reg, BaseReg, 0);
  case Operation::Sh:
    return qcestype(0x6u, 0x2u, Reg, BaseReg, 0);
  case Operation::Sw:
    return qcestype(0x6u, 0x3u, Reg, BaseReg, 0);
  }
  llvm_unreachable("Unexpected Operation!");
}

uint32_t RISCVLDBackend::QCAccess::build32Bit(unsigned BaseReg) const {
  switch (Op) {
  case Operation::Unknown:
    return 0;
  case Operation::Lb:
    return itype(0x03u | (0x0u << 12), Reg, BaseReg, 0);
  case Operation::Lh:
    return itype(0x03u | (0x1u << 12), Reg, BaseReg, 0);
  case Operation::Lw:
    return itype(0x03u | (0x2u << 12), Reg, BaseReg, 0);
  case Operation::Lbu:
    return itype(0x03u | (0x4u << 12), Reg, BaseReg, 0);
  case Operation::Lhu:
    return itype(0x03u | (0x5u << 12), Reg, BaseReg, 0);
  case Operation::Sb:
    return stype(0x23u | (0x0u << 12), Reg, BaseReg, 0);
  case Operation::Sh:
    return stype(0x23u | (0x1u << 12), Reg, BaseReg, 0);
  case Operation::Sw:
    return stype(0x23u | (0x2u << 12), Reg, BaseReg, 0);
  }
  llvm_unreachable("Unexpected Operation!");
}

bool RISCVLDBackend::doRelaxationQCAccess32(Relocation *QCELiReloc,
                                            Relocation *AccessReloc,
                                            Relocator::DWord G) {
  Fragment *frag = QCELiReloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  uint64_t qceli_instr = QCELiReloc->getTarget();
  if ((qceli_instr & 0xf07fu) != 0x1fu)
    return false;
  unsigned qceli_rd = extractBits(qceli_instr, 11, 7);
  if (qceli_rd == X_ZERO)
    return false;

  uint32_t access_instr = 0;
  AccessReloc->getTargetRef()->memcpy(&access_instr, sizeof(access_instr), 0);
  QCAccess Access = {};

  // Decode the RV32I access instruction so we have enough information to
  // know what width the access is, what its operand register is (rd for loads,
  // rs2 for stores), and (for loads) whether it does a sign or zero extension.
  // Its size will always be 4 bytes in this function, but we need that for the
  // doRelaxationQCCommon.
  switch (extractBits(access_instr, 6, 0)) {
  case 0x03u:
    // Loads are I-type
    Access.Reg = extractBits(access_instr, 11, 7);
    Access.Offset = llvm::SignExtend64<12>(extractBits(access_instr, 31, 20));
    Access.Size = 4;
    switch (extractBits(access_instr, 14, 12)) {
    case 0b000u:
      Access.Op = QCAccess::Operation::Lb;
      break;
    case 0b100u:
      Access.Op = QCAccess::Operation::Lbu;
      break;
    case 0b001u:
      Access.Op = QCAccess::Operation::Lh;
      break;
    case 0b101u:
      Access.Op = QCAccess::Operation::Lhu;
      break;
    case 0b010u:
      Access.Op = QCAccess::Operation::Lw;
      break;
    default:
      return false;
    }
    break;
  case 0x23u:
    // Stores are S-type
    Access.Reg = extractBits(access_instr, 24, 20);
    Access.Offset =
        llvm::SignExtend64<12>((extractBits(access_instr, 31, 25) << 5) |
                               extractBits(access_instr, 11, 7));
    Access.Size = 4;
    switch (extractBits(access_instr, 14, 12)) {
    case 0b000u:
      Access.Op = QCAccess::Operation::Sb;
      break;
    case 0b001u:
      Access.Op = QCAccess::Operation::Sh;
      break;
    case 0b010u:
      Access.Op = QCAccess::Operation::Sw;
      break;
    default:
      return false;
    }
    break;
  default:
    return false;
  }

  // Check rd of qc.e.li against base register of access
  if (qceli_rd != extractBits(access_instr, 19, 15))
    return false;

  assert(Access.isValid() && "function should have returned if access invalid");
  return doRelaxationQCAccessCommon(QCELiReloc, AccessReloc, G, Access);
}

bool RISCVLDBackend::doRelaxationQCAccess16(Relocation *QCELiReloc,
                                            Relocation *AccessReloc,
                                            Relocator::DWord G) {
  Fragment *frag = QCELiReloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  uint64_t qceli_instr = QCELiReloc->getTarget();
  if ((qceli_instr & 0xf07fu) != 0x1fu)
    return false;
  unsigned qceli_rd = extractBits(qceli_instr, 11, 7);
  if (qceli_rd == X_ZERO)
    return false;

  uint16_t access_instr = 0;
  AccessReloc->getTargetRef()->memcpy(&access_instr, sizeof(access_instr), 0);
  QCAccess Access = {};

  Access.Size = 2;
  Access.Reg = 8 + extractBits(access_instr, 4, 2);

  // Decode the RV32 Zca/Zcb access instruction so we have enough information to
  // know what width the access is, what its operand register is (rd for loads,
  // rs2 for stores), and (for loads) whether it does a sign or zero extension.
  // Its size will always be 2 bytes in this function, but we need that for the
  // doRelaxationQCCommon.
  //
  // This decoding is more complex than for 32-bit instructions as the 16-bit
  // instructions are much less regular.
  if ((access_instr & 0x3u) != 0x0u)
    return false;
  switch (extractBits(access_instr, 15, 13)) {
  case 0b010u:
    // c.lw: CL-format
    Access.Op = QCAccess::Operation::Lw;
    Access.Offset = (extractBits(access_instr, 5, 5) << 6) |
                    (extractBits(access_instr, 12, 10) << 3) |
                    (extractBits(access_instr, 6, 6) << 2);
    break;
  case 0b110u:
    // c.sw: CS-format
    Access.Op = QCAccess::Operation::Sw;
    Access.Offset = (extractBits(access_instr, 5, 5) << 6) |
                    (extractBits(access_instr, 12, 10) << 3) |
                    (extractBits(access_instr, 6, 6) << 2);
    break;
  case 0b100u:
    switch (extractBits(access_instr, 11, 10)) {
    case 0b00u:
      // c.lbu: off[1:0] = {instr[5], instr[6]}, byte offset 0-3
      Access.Op = QCAccess::Operation::Lbu;
      Access.Offset = (extractBits(access_instr, 5, 5) << 1) |
                      extractBits(access_instr, 6, 6);
      break;
    case 0b01u:
      // c.lhu/c.lh: off[1] = instr[5], halfword offset 0 or 2
      if (extractBits(access_instr, 6, 6) == 0b1u)
        Access.Op = QCAccess::Operation::Lh;
      else
        Access.Op = QCAccess::Operation::Lhu;
      Access.Offset = extractBits(access_instr, 5, 5) << 1;
      break;
    case 0b10u:
      // c.sb: off[1:0] = {instr[5], instr[6]}, byte offset 0-3
      Access.Op = QCAccess::Operation::Sb;
      Access.Offset = (extractBits(access_instr, 5, 5) << 1) |
                      extractBits(access_instr, 6, 6);
      break;
    case 0b11u:
      // c.sh: off[1] = instr[5], halfword offset 0 or 2
      Access.Op = QCAccess::Operation::Sh;
      Access.Offset = extractBits(access_instr, 5, 5) << 1;
      break;
    default:
      llvm_unreachable("Impossible Encoding");
    }
    break;
  default:
    return false;
  }

  // Check rd of qc.e.li against base register of access
  if (qceli_rd != 8 + extractBits(access_instr, 9, 7))
    return false;

  assert(Access.isValid() && "function should have returned if access invalid");
  return doRelaxationQCAccessCommon(QCELiReloc, AccessReloc, G, Access);
}

bool RISCVLDBackend::doRelaxationQCAccessCommon(Relocation *QCELiReloc,
                                                Relocation *AccessReloc,
                                                Relocator::DWord G,
                                                QCAccess Access) {
  /* Four relaxation variants, applied in priority order:
   * -- GP-relative standard: -> GP-relative 32-bit load/store (saves 6/4 bytes)
   * -- Absolute standard:    -> x0-based 32-bit load/store (saves 6/4 bytes)
   * -- GP-relative xqcilo:   -> 6-byte qc.e.l/qc.e.s (saves 4/2 bytes)
   * -- Absolute xqcilo:      -> 6-byte qc.e.l/qc.e.s (saves 4/2 bytes)
   * All variants require --relax-xqci since qc.e.li is itself an xqci insn.
   */

  assert(Access.isValid() &&
         "function should only be called with valid access info");

  RegionFragmentEx *region =
      llvm::cast<RegionFragmentEx>(QCELiReloc->getTargetRef()->getFragment());
  uint64_t qceli_offset = QCELiReloc->getTargetRef()->getOffset();

  Relocator::Address S = getSymbolValuePLT(*QCELiReloc);
  Relocator::DWord A = QCELiReloc->getAddend();
  Relocator::Address Value = S + A;
  // The effective address includes the offset from the access instruction;
  // all range checks operate on this adjusted value.
  Relocator::Address AdjValue = Value + (Relocator::DWord)Access.Offset;
  size_t SymbolSize = QCELiReloc->getSymInfo()->getOutputSymbol()->getSize();

  // These relaxations need to be enabled, and we need to be 32-bit.
  bool CanRelaxXqci = getConfig().getOptions().getRISCVRelax() &&
                      getConfig().getTargetOptions().is32Bits() &&
                      getConfig().getOptions().getRISCVRelaxXqci();

  bool CanRelaxGPStd =
      CanRelaxXqci && getConfig().getOptions().getRISCVGPRelax() &&
      !getConfig().isSharedLibraryOrPIE() && G != 0 && S != 0 &&
      fitsInGP<12>(G, AdjValue, region, QCELiReloc->targetSection(),
                   SymbolSize);

  bool CanRelaxAbsStd = CanRelaxXqci &&
                        getConfig().getOptions().getRISCVZeroRelax() &&
                        S != 0 && llvm::isInt<12>(getSignedAddress(AdjValue));

  bool CanRelaxGPXqci =
      CanRelaxXqci && getConfig().getOptions().getRISCVGPRelax() &&
      !getConfig().isSharedLibraryOrPIE() && G != 0 && S != 0 &&
      fitsInGP<26>(G, AdjValue, region, QCELiReloc->targetSection(),
                   SymbolSize);

  bool CanRelaxAbsXqci = CanRelaxXqci &&
                         getConfig().getOptions().getRISCVZeroRelax() &&
                         S != 0 && llvm::isInt<26>(getSignedAddress(AdjValue));

  const char *msg = "RISCV_QC_E_LI_ACCESS";

  // This replaces the `qc.e.li; access` sequence with a 4-byte RVI access
  // instruction
  auto ApplyStdRelax = [&](unsigned BaseReg, Relocation::Type RelocLoad,
                           Relocation::Type RelocStore,
                           const char *VariantMsg) {
    uint32_t new_access = Access.build32Bit(BaseReg);
    region->replaceInstruction(qceli_offset, QCELiReloc,
                               reinterpret_cast<uint8_t *>(&new_access), 4);
    QCELiReloc->setTargetData(new_access);
    QCELiReloc->setAddend(A + (Relocator::DWord)Access.Offset);
    QCELiReloc->setType(Access.isLoad() ? RelocLoad : RelocStore);
    relaxDeleteBytes(VariantMsg, *region, QCELiReloc, qceli_offset + 4,
                     2 + Access.Size);
    AccessReloc->setType(llvm::ELF::R_RISCV_NONE);
  };

  // This replaces the `qc.e.li; access` sequence with a 6-byte Xqcilo access
  // instruction.
  auto ApplyXqciloRelax = [&](unsigned BaseReg, Relocation::Type RelocLoad,
                              Relocation::Type RelocStore,
                              const char *VariantMsg) {
    uint64_t new_access = Access.build48Bit(BaseReg);
    region->replaceInstruction(qceli_offset, QCELiReloc,
                               reinterpret_cast<uint8_t *>(&new_access), 6);
    QCELiReloc->setTargetData(new_access);
    QCELiReloc->setAddend(A + (Relocator::DWord)Access.Offset);
    QCELiReloc->setType(Access.isLoad() ? RelocLoad : RelocStore);
    relaxDeleteBytes(VariantMsg, *region, QCELiReloc, qceli_offset + 6,
                     Access.Size);
    AccessReloc->setType(llvm::ELF::R_RISCV_NONE);
  };

  // 1. GP-relative standard
  if (CanRelaxGPStd) {
    ApplyStdRelax(X_GP, ELF::riscv::internal::R_RISCV_GPREL_I,
                  ELF::riscv::internal::R_RISCV_GPREL_S,
                  "RISCV_QC_E_LI_ACCESS_GP_STD");
    return true;
  }
  // 2. Absolute standard
  if (CanRelaxAbsStd) {
    ApplyStdRelax(X_ZERO, llvm::ELF::R_RISCV_LO12_I, llvm::ELF::R_RISCV_LO12_S,
                  "RISCV_QC_E_LI_ACCESS_ABS_STD");
    return true;
  }
  // 3. GP-relative xqcilo
  if (CanRelaxGPXqci) {
    ApplyXqciloRelax(X_GP, ELF::riscv::internal::R_RISCV_QC_GPREL26_I,
                     ELF::riscv::internal::R_RISCV_QC_GPREL26_S,
                     "RISCV_QC_E_LI_ACCESS_GP_XQCI");
    reportMissedRelaxation(msg, *region, qceli_offset, 2,
                           QCELiReloc->getSymInfo());
    return true;
  }
  // 4. Absolute xqcilo
  if (CanRelaxAbsXqci) {
    ApplyXqciloRelax(X_ZERO, ELF::riscv::internal::R_RISCV_QC_ABS26_I,
                     ELF::riscv::internal::R_RISCV_QC_ABS26_S,
                     "RISCV_QC_E_LI_ACCESS_ABS_XQCI");
    reportMissedRelaxation(msg, *region, qceli_offset, 2,
                           QCELiReloc->getSymInfo());
    return true;
  }

  if (CanRelaxXqci)
    reportMissedRelaxation(msg, *region, qceli_offset, Access.Size,
                           QCELiReloc->getSymInfo());
  return false;
}

bool RISCVLDBackend::doRelaxationTLSDESC(Relocation &R, bool Relax) {

  Fragment *frag = R.getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  const StringRef RelaxType = "RISCV_TLSDESC";
  const ResolveInfo &Sym = *R.getSymInfo();
  size_t offset = R.getTargetRef()->getOffset();

  // In executables, TLSDESC relocations are either removed, when the
  // instruction is replaced with a NOP, or replaced with one of a
  // different type. The conditions and the instruction substitution rules are
  // the same whether or not relaxation is enabled.
  auto attempt = [&]() -> bool {
    bool Relaxed = Relax && getConfig().getOptions().getRISCVRelax() &&
                   getConfig().getOptions().getRISCVRelaxTLSDESC();
    if (Relaxed)
      relaxDeleteBytes(RelaxType, *region, &R, offset, 4);
    else {
      // Otherwise, the instruction is replaced with a NOP.
      reportMissedRelaxation(RelaxType, *region, offset, 4, &Sym);
      uint32_t NOPi32 = static_cast<uint32_t>(NOP);
      region->replaceInstruction(
          offset, &R, reinterpret_cast<uint8_t *>(&NOPi32), 4);
    }
    R.setType(llvm::ELF::R_RISCV_NONE);
    return Relaxed;
  };

  // The first two instructions are always deleted.
  if (R.getType() == llvm::ELF::R_RISCV_TLSDESC_HI20 ||
      R.getType() == llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12)
    return attempt();

  // We need the base relocation to get the symbol and the original addend.
  const Relocation *BaseReloc = getBaseReloc(R);
  if (!BaseReloc)
    return false;

  bool IsLocalExec = !isSymbolPreemptible(*BaseReloc->getSymInfo());
  if (IsLocalExec) {
    // We only need the symbol value to determine if it fits in 12 bits so we
    // can use the short form. Hopefully, it will not increase later.
    int64_t S = getRelocator()->getSymValue(BaseReloc);
    int64_t A = BaseReloc->getAddend();
    int64_t Value = S + A;
    bool IsShortForm = hi20(Value) == 0;
    if (IsShortForm) {
      // LE short form is one ADDI instruction.
      switch (R.getType()) {
      case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
        return attempt();
      case llvm::ELF::R_RISCV_TLSDESC_CALL:
        // addi a0, zero, %lo(S)
        R.setTargetData(itype(ADDI, X_A0, X_ZERO, 0));
        R.setType(llvm::ELF::R_RISCV_LO12_I);
        break;
      }
    } else {
      // LE long form is LUI + ADDI.
      switch (R.getType()) {
      case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
        // lui a0, %hi(S)
        R.setTargetData(utype(LUI, X_A0, 0));
        R.setType(llvm::ELF::R_RISCV_HI20);
        // Inherit the original addend from the instruction we have deleted.
        R.setAddend(BaseReloc->getAddend());
        break;
      case llvm::ELF::R_RISCV_TLSDESC_CALL:
        // addi a0, a0, %lo(S)
        R.setTargetData(itype(ADDI, X_A0, X_A0, 0));
        R.setType(llvm::ELF::R_RISCV_LO12_I);
        break;
      }
    }
  } else {
    // Initial executable: AUIPC + GOT LW/LD:
    switch (R.getType()) {
    case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
      // auipc a0, %got_pcrel_hi(S)
      R.setTargetData(utype(AUIPC, X_A0, 0));
      R.setType(llvm::ELF::R_RISCV_GOT_HI20);
      // Inherit the original addend from the instruction we have deleted.
      R.setAddend(BaseReloc->getAddend());
      break;
    case llvm::ELF::R_RISCV_TLSDESC_CALL:
      // lw/ld a0, a0+%pcrel_lo(S)
      // The correspondence between this relocation and the corresponding HI20
      // stays the same even its type changes.
      R.setTargetData(itype(getConfig().getTargetOptions().is32Bits() ? LW : LD,
                            X_A0, X_A0, 0));
      R.setType(llvm::ELF::R_RISCV_PCREL_LO12_I);
      break;
    }
  }

  return true;
}

bool RISCVLDBackend::doRelaxationAlign(Relocation *RelocToProcess) {
  FragmentRef *Ref = RelocToProcess->getTargetRef();
  Fragment *frag = Ref->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  uint64_t offset = Ref->getOffset();
  if (!region)
    return false;
  uint32_t Alignment = 1;

  // Compute the smallest power of 2, greater than the addend.
  while (Alignment <= RelocToProcess->getAddend())
    Alignment = Alignment * 2;

  uint64_t SymValue = frag->getOutputELFSection()->getAddr() +
                      Ref->getOutputOffset(getModule(), getConfig());

  // Figure out how far we are from the TargetAddress
  uint64_t TargetAddress = SymValue;
  alignAddress(TargetAddress, Alignment);
  uint32_t NopBytesToAdd = TargetAddress - SymValue;
  if (NopBytesToAdd > RelocToProcess->getAddend()) {
    getConfig().raise(Diag::error_riscv_relaxation_align)
        << RelocToProcess->getAddend() << NopBytesToAdd
        << region->getOwningSection()->getName()
        << llvm::utohexstr(region->mapOffset(offset + NopBytesToAdd), true)
        << region->getOwningSection()
               ->getInputFile()
               ->getInput()
               ->decoratedPath();
    return false;
  }

  uint32_t DeleteBytes = RelocToProcess->getAddend() - NopBytesToAdd;
  bool DuplicateAlign =
      region->wouldOverlap(offset + NopBytesToAdd, DeleteBytes);
  if (!DuplicateAlign && DeleteBytes == 0) {
    for (Relocation *Other : region->getOwningSection()->getRelocations()) {
      if (Other != RelocToProcess &&
          Other->getType() == llvm::ELF::R_RISCV_ALIGN &&
          Other->getTargetRef()->getFragment() == frag &&
          Other->getTargetRef()->getOffset() == offset) {
        DuplicateAlign = true;
        break;
      }
    }
  }
  if (DuplicateAlign) {
    getConfig().raise(Diag::error_riscv_duplicate_align_reloc)
        << region->getOwningSection()->getName()
        << llvm::utohexstr(region->mapOffset(offset), true)
        << region->getOwningSection()
               ->getInputFile()
               ->getInput()
               ->decoratedPath();
    return false;
  }

  if (DeleteBytes == 0)
    return false;

  if (getModule().getPrinter()->isVerbose())
    getConfig().raise(Diag::add_nops)
        << "RISCV_ALIGN" << NopBytesToAdd
        << region->getOwningSection()->getName()
        << llvm::utohexstr(region->mapOffset(offset), true)
        << region->getOwningSection()
               ->getInputFile()
               ->getInput()
               ->decoratedPath();

  region->addRequiredNops(offset, NopBytesToAdd);
  relaxDeleteBytes("RISCV_ALIGN", *region, RelocToProcess,
                   offset + NopBytesToAdd, DeleteBytes, NopBytesToAdd);
  // Set the reloc to do nothing.
  RelocToProcess->setType(llvm::ELF::R_RISCV_NONE);
  AppliedAlignRelocs.insert(RelocToProcess);
  return true;
}

template <unsigned N>
bool RISCVLDBackend::fitsInGP(Relocator::DWord G, Relocation::DWord Value,
                              Fragment *Frag, ELFSection *TargetSection,
                              size_t SymSize) const {
  int64_t X = 0;

  int64_t Alignment = 0;
  // TargetSection may be invalid when using Absolute symbols
  OutputSectionEntry *TargetFragOutputSection =
      TargetSection ? TargetSection->getOutputSection() : nullptr;

  // Dont try to relax if the target section is associated with NOLOAD
  // and is not assigned a segment.
  if (TargetFragOutputSection && !TargetFragOutputSection->getLoadSegment())
    return false;

  // Handle symbols not in the output section
  OutputSectionEntry *GPOutputSection =
      GlobalPointerSection ? GlobalPointerSection->getOutputSection() : nullptr;
  if (TargetSection) {
    if (GPOutputSection != TargetFragOutputSection &&
        (TargetSection->getSize())) {
      Alignment =
          TargetFragOutputSection->getLoadSegment()->getMaxSectionAlign();
    } else {
      Alignment = TargetSection->getAddrAlign();
    }
  }
  if (Value >= G)
    X = Value - G + Alignment + SymSize;
  else
    X = Value - G - Alignment - SymSize;
  return llvm::isInt<N>(X);
}

bool RISCVLDBackend::addSymbolToOutput(ResolveInfo *Info) {
  // For Partial Links, we want to preserve all the symbols.
  if (getConfig().isLinkPartial())
    return true;
  // If the linker is using emit relocs, all relocations need to be
  // emitted.
  if (getConfig().getOptions().getEmitRelocs())
    return true;
  // Any local labels are discarded.
  if (!getConfig().getOptions().shouldKeepLabels() && Info->isLocal() &&
      Info->getName().starts_with(".L")) {
    FragmentRef *Ref = Info->getOutputSymbol()->getFragRef();
    if (Ref && Ref->getFragment())
      Ref->getFragment()->addSymbol(Info);
    LabeledSymbols.push_back(Info);
    return false;
  }
  return true;
}
bool RISCVLDBackend::isGOTReloc(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_RISCV_GOT_HI20:
  case llvm::ELF::R_RISCV_TLS_GOT_HI20:
  case llvm::ELF::R_RISCV_TLS_GD_HI20:
    return true;
  default:
    break;
  }
  return false;
}

bool RISCVLDBackend::doRelaxationGOT(Relocation &Reloc) {
  Fragment *frag = Reloc.getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  const Relocation *BaseReloc = Reloc.getType() == llvm::ELF::R_RISCV_GOT_HI20
                                    ? &Reloc
                                    : getBaseReloc(Reloc);
  if (!BaseReloc)
    return false;

  // Until recently, the calculation for R_RISCV_GOT_HI20 was `G + GOT + A - P`
  // where non-zero addends were allowed. The addend must now be zero and has
  // been removed from the calculation. eld should ignore any non-zero addends
  // for the relocations involved here, but assert to be sure as it is unclear
  // how non-zero addends should be handled in this relaxation.
  assert(!Reloc.getAddend() && !BaseReloc->getAddend() &&
         "Unexpected non-zero addend!");

  ResolveInfo *SymInfo = BaseReloc->getSymInfo();
  // The psABI only includes "it’s bound at link time to be within the object"
  // as a condition for the relative case. But, absolute symbols are seemingly
  // also preemptible, so ignoring this check in the absolute case could mean a
  // change in behavior if the relaxation is performed. Treat this as a general
  // requirement for the relaxation.
  if (isSymbolPreemptible(*SymInfo))
    return false;

  if (SymInfo->isIFunc())
    return false;

  Relocator::DWord S = getSymbolValuePLT(*BaseReloc);
  uint64_t Offset = Reloc.getTargetRef()->getOffset();
  StringRef SymName = SymInfo->getNameData();
  StringRef RelaxName = "RISCV_GOT_LOAD";
  bool GOTRelaxEnabled = getConfig().getOptions().getRISCVRelax() &&
                         getConfig().getOptions().getRISCVRelaxGOT();
  if (SymInfo->isAbsolute() || SymInfo->isWeakUndef()) {
    // Comments elsewhere mention eld uses zero as an indicator of an unknown
    // symbol value, so conservatively follow suit and skip this relaxation for
    // symbols of value zero.
    bool SymbolValueMayBeUnknown = S == 0 && !SymInfo->isWeakUndef();
    bool CanRelaxToAddi =
        GOTRelaxEnabled && !SymbolValueMayBeUnknown && llvm::isInt<12>(S);
    if (Reloc.getType() == llvm::ELF::R_RISCV_GOT_HI20) {
      if (!CanRelaxToAddi) {
        reportMissedRelaxation(RelaxName, *region, Offset, 4, SymInfo);
        return false;
      }

      Reloc.setType(llvm::ELF::R_RISCV_NONE);
      relaxDeleteBytes(RelaxName, *region, &Reloc, Offset, 4);
      setRelocGOTLoadRelaxed(&Reloc);
      return true;
    }

    assert(Reloc.getType() == llvm::ELF::R_RISCV_PCREL_LO12_I &&
           "Unexpected relocation type!");
    uint64_t Instr = Reloc.getTarget();
    unsigned rd = (Instr >> 7) & 0x1Fu;
    bool CanRelaxToCLi =
        GOTRelaxEnabled && getConfig().getOptions().getRISCVRelaxToC() &&
        rd != 0 && !SymbolValueMayBeUnknown && llvm::isInt<6>(S);
    if (CanRelaxToCLi) {
      unsigned CLi = 0x4001u | rd << 7;
      region->replaceInstruction(Offset, &Reloc,
                                 reinterpret_cast<uint8_t *>(&CLi), 2);
      Reloc.setTargetData(CLi);
      Reloc.setType(ELF::riscv::internal::R_RISCV_RVC_LI);
      Reloc.setSymInfo(SymInfo);
      relaxDeleteBytes(RelaxName, *region, &Reloc, Offset + 2, 2);

      if (getModule().getPrinter()->isVerbose())
        getConfig().raise(Diag::relax_to_compress)
            << "RISCV_LI_C" << llvm::utohexstr(Instr, true, 8)
            << llvm::utohexstr(CLi, true, 4) << SymName
            << region->getOwningSection()->getName()
            << llvm::utohexstr(region->mapOffset(Offset), true)
            << region->getOwningSection()
                   ->getInputFile()
                   ->getInput()
                   ->decoratedPath();

      setRelocGOTLoadRelaxed(&Reloc);
      return true;
    }

    if (CanRelaxToAddi) {
      unsigned Addi = itype(ADDI, rd, X_ZERO, 0);
      region->replaceInstruction(Offset, &Reloc,
                                 reinterpret_cast<uint8_t *>(&Addi), 4);
      Reloc.setTargetData(Addi);
      Reloc.setType(llvm::ELF::R_RISCV_LO12_I);
      // Report the two bytes missed if we had been able to use `c.li`.
      reportMissedRelaxation(RelaxName, *region, Offset, 2, SymInfo);
      setRelocGOTLoadRelaxed(&Reloc);
      return true;
    }

    return false;
  }

  Relocator::Address P = BaseReloc->place(getModule(), getConfig());
  // Again avoid relaxing symbols with value zero in case they indicate a symbol
  // with an unknown value. Make an exception for RV32 as a
  // PCREL_HI20/PCREL_LO12_I pair can reach the entire address space.
  bool SymKnownInRange = getConfig().getTargetOptions().is32Bits() ||
                         (S != 0 && llvm::isInt<32>((S - P) + 0x800));
  if (!GOTRelaxEnabled || !SymKnownInRange) {
    // Still report a missed relaxation as we could have avoided a GOT access
    // even if it doesn't save any bytes.
    if (Reloc.getType() == llvm::ELF::R_RISCV_PCREL_LO12_I)
      reportMissedRelaxation(RelaxName, *region, Offset, 0, SymInfo);
    return false;
  }

  if (Reloc.getType() == llvm::ELF::R_RISCV_GOT_HI20) {
    assert((Reloc.getTarget() & 0x7Fu) == 0x17 &&
           "Expected an auipc instruction!");
    Reloc.setType(llvm::ELF::R_RISCV_PCREL_HI20);
    setRelocGOTLoadRelaxed(&Reloc);
    return true;
  }

  assert(Reloc.getType() == llvm::ELF::R_RISCV_PCREL_LO12_I &&
         "Unexpected relocation type!");
  // Rewrite the I-type to an addi, preserving rs1 and rd only.
  uint32_t Addi = (Reloc.getTarget() & 0xF8F80u) | 0x13u;
  region->replaceInstruction(Offset, &Reloc, reinterpret_cast<uint8_t *>(&Addi),
                             4);
  Reloc.setTargetData(Addi);
  setRelocGOTLoadRelaxed(&Reloc);
  return true;
}

bool RISCVLDBackend::doRelaxationPC(Relocation *Reloc, Relocator::DWord G) {

  // There is no GP for shared objects.
  if (getConfig().isSharedLibraryOrPIE())
    return false;

  if (DisableGPRelocs.count(Reloc))
    return false;

  Fragment *frag = Reloc->getTargetRef()->getFragment();
  RegionFragmentEx *region = llvm::dyn_cast<RegionFragmentEx>(frag);
  if (!region)
    return false;

  // Test if the symbol with size can fall in 12 bits.
  size_t SymbolSize = Reloc->getSymInfo()->getOutputSymbol()->getSize();
  Relocator::DWord S = getSymbolValuePLT(*Reloc);
  Relocator::DWord A = Reloc->getAddend();

  Relocation::Type new_type = 0x0;
  Relocation::Type type = Reloc->getType();
  switch (type) {
  case llvm::ELF::R_RISCV_PCREL_LO12_I:
    new_type = ELF::riscv::internal::R_RISCV_GPREL_I;
    break;
  case llvm::ELF::R_RISCV_PCREL_LO12_S:
    new_type = ELF::riscv::internal::R_RISCV_GPREL_S;
    break;
  default:
    break;
  }

  Relocation *HIReloc = Reloc;
  if (new_type) {
    // Lookup reloc to get actual addend of HI.
    HIReloc = getBaseReloc(*Reloc);
    // If this is a GOT relocation, we cannot convert
    // this relative to GP.
    if (isGOTReloc(*HIReloc))
      return false;
    if (!HIReloc)
      ASSERT(0, "HIReloc not found! Internal Error!");
    S = getSymbolValuePLT(*HIReloc);
    A = HIReloc->getAddend();
    SymbolSize = HIReloc->getSymInfo()->getOutputSymbol()->getSize();
  }

  uint64_t offset = Reloc->getTargetRef()->getOffset();
  bool CanRelax =
      getConfig().getOptions().getRISCVRelax() &&
      getConfig().getOptions().getRISCVGPRelax() && G != 0 &&
      fitsInGP<12>(G, S + A, frag, Reloc->targetSection(), SymbolSize);

  // HI will be deleted, Low will be converted to use gp as base.
  if (type == llvm::ELF::R_RISCV_PCREL_HI20) {
    if (!CanRelax) {
      reportMissedRelaxation("RISCV_PC_GP", *region, offset, 4,
                             Reloc->getSymInfo());
      return false;
    }

    relaxDeleteBytes("RISCV_PC_GP", *region, Reloc, offset, 4);
    region->attachDecision(Reloc, llvm::ELF::R_RISCV_NONE);
    GPRelaxRecords.push_back({Reloc, HIReloc, region, RelaxKind::PcGp});
    return true;
  }

  if (!CanRelax)
    return false;

  uint64_t instr = Reloc->getTarget();
  uint64_t mask = 0x1F << 15;
  instr = (instr & ~mask) | (0x3 << 15);
  region->recordRewrite(Reloc, offset, new_type, instr, 4, A);
  FragmentsWithPendingRelaxEdits.insert(region);
  GPRelaxRecords.push_back({Reloc, HIReloc, region, RelaxKind::PcGp});
  return true;
}

bool RISCVLDBackend::shouldIgnoreRelocSync(Relocation *RelocToProcess) const {
  // Ignore all relaxation relocations for now, later based on
  // user specified command line flags.
  switch (RelocToProcess->getType()) {
  case llvm::ELF::R_RISCV_NONE:
  // Must ignore Relax and Align even relaxation is enabled
  case llvm::ELF::R_RISCV_RELAX:
  case llvm::ELF::R_RISCV_ALIGN:
  case llvm::ELF::R_RISCV_VENDOR:
  // ULEB128 relocations are handled separately
  case llvm::ELF::R_RISCV_SET_ULEB128:
  case llvm::ELF::R_RISCV_SUB_ULEB128:
    return true;
  default: {
    using namespace eld::ELF::riscv;
    if (RelocToProcess->getType() >= internal::FirstNonstandardRelocation &&
        RelocToProcess->getType() <= internal::LastNonstandardRelocation)
      return true;
    break;
  }
  }
  return false;
}

void RISCVLDBackend::translatePseudoRelocation(Relocation *Reloc) {
  // Convert the call to R_RISCV_PCREL_HI20
  Reloc->setType(llvm::ELF::R_RISCV_PCREL_HI20);

  // THe JALR is for a label created when PC was added to the high part of
  // address and saved in a register. Account for the change in PC when
  // computing lower 12 bits.
  uint64_t offset = Reloc->getTargetRef()->getOffset();
  FragmentRef *FragRef =
      make<FragmentRef>(*(Reloc->getTargetRef()->getFragment()), offset + 4);
  Relocation *RelocJalr = Relocation::Create(llvm::ELF::R_RISCV_PCREL_LO12_I,
                                             32, FragRef, Reloc->getAddend());
  BaseRelocs[RelocJalr] = Reloc;
  BaseRelocRefs[Reloc].push_back(RelocJalr);
  RelocJalr->setSymInfo(Reloc->getSymInfo());
  getInternalRelocs().push_back(RelocJalr);
}

enum RelaxationPass {
  RELAXATION_ILUT, // Must start at zero
  RELAXATION_CALL,
  RELAXATION_PC,
  RELAXATION_LUI,
  RELAXATION_TLSDESC,
  RELAXATION_ALIGN,
  RELAXATION_PASS_COUNT, // Number of passes
};

void RISCVLDBackend::preRelaxation() {
  // Table-jump candidates require full relocation/symbol state, so defer this
  // initialization until just before the relaxation pass.
  initTableJump();
  initILUT();
}

void RISCVLDBackend::mayBeRelax(int RelaxationPass, bool &Finished) {
  Finished = true;

  if (relaxation_pass == RELAXATION_ILUT) {
    if (ILUTFragment && !ILUTApplied) {
      ILUTApplied = true;
      ILUTFragment->applyRelaxations();
    }
    Finished = false;
    return;
  }

  // TLSDESC relaxations only apply to executables.
  if (RelaxationPass == RELAXATION_TLSDESC &&
      !getConfig().isBuildingExecutable())
    return;

  // RELAXATION_ALIGN pass, which is the last pass, will set Finished to
  // false if it has made changes. It is needed to call createProgramHdrs()
  // again in the outer loop. Therefore, this function may be entered once more,
  // for no good reason.
  if (RelaxationPass >= RELAXATION_PASS_COUNT) {
    return;
  }

  // retrieve gp value, .data + 0x800
  Relocator::DWord GP = 0x0;
  if (GlobalPointerSymbol)
    GP = GlobalPointerSymbol->getValue();

  // start relocation relaxation
  for (auto &input : getModule().getObjectList()) {
    ELFObjectFile *ObjFile = llvm::dyn_cast<ELFObjectFile>(input);
    if (!ObjFile)
      continue;
    for (auto &rs : ObjFile->getRelocationSections()) {
      // bypass the reloc section if section is ignored/discarded.
      if (rs->isIgnore())
        continue;
      if (rs->isDiscard())
        continue;
      auto RelocList = rs->getLink()->getRelocations();
      for (llvm::SmallVectorImpl<Relocation *>::iterator it = RelocList.begin();
           getConfig().getDiagEngine()->diagnose() && it != RelocList.end();
           ++it) {
        auto CurrentReloc = *it;
        Relocation::Type type = CurrentReloc->getType();

        // Processing of R_RISCV_ALIGN is unconditional.
        if (RelaxationPass == RELAXATION_ALIGN) {
          if (type == llvm::ELF::R_RISCV_ALIGN &&
              doRelaxationAlign(CurrentReloc))
            Finished = false;
          continue;
        }

        if (RelaxationPass == RELAXATION_TLSDESC) {
          // doRelaxationTLSDESC is used for both TLSDESC optimizations and
          // relaxations, therefore this function should be called regardless
          // of whether relaxations are enabled.
          switch (type) {
          case llvm::ELF::R_RISCV_TLSDESC_HI20:
          case llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12:
          case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
          case llvm::ELF::R_RISCV_TLSDESC_CALL: {
            // In the TLSDESC relaxation sequence, only the instruction with
            // R_RISCV_TLSDESC_HI20 can be marked with R_RISCV_RELAX to indicate
            // that the whole sequence is relaxable. So the other three
            // relocation types will inherit this knowledge from the
            // R_RISCV_TLSDESC_HI20 relocation.
            bool Relax;
            if (type == llvm::ELF::R_RISCV_TLSDESC_HI20)
              Relax = hasRelax(*CurrentReloc);
            else {
              const Relocation *BaseReloc = getBaseReloc(*CurrentReloc);
              Relax = BaseReloc && hasRelax(*BaseReloc);
            }
            doRelaxationTLSDESC(*CurrentReloc, Relax);
            break;
          }
          }
          continue;
        }

        // try to relax
        if (!hasRelax(*CurrentReloc))
          continue;

        switch (RelaxationPass) {
        case RELAXATION_CALL:
          switch (type) {
          case llvm::ELF::R_RISCV_CALL:
          case llvm::ELF::R_RISCV_CALL_PLT:
            doRelaxationCall(CurrentReloc);
            break;
          case llvm::ELF::R_RISCV_JAL:
            doRelaxationJal(CurrentReloc);
            break;
          case ELF::riscv::internal::R_RISCV_QC_E_CALL_PLT:
            doRelaxationQCCall(CurrentReloc);
            break;
          }
          break;
        case RELAXATION_PC:
          switch (type) {
          case llvm::ELF::R_RISCV_PCREL_HI20:
          case llvm::ELF::R_RISCV_PCREL_LO12_S:
            doRelaxationPC(CurrentReloc, GP);
            break;
          case llvm::ELF::R_RISCV_PCREL_LO12_I: {
            const Relocation *HIReloc = getBaseReloc(*CurrentReloc);
            if (!HIReloc)
              break;

            if (HIReloc->getType() == llvm::ELF::R_RISCV_GOT_HI20 ||
                relocWasGOTLoadRelaxed(HIReloc)) {
              if (hasRelax(*HIReloc) && allGOTLOsRelaxable(*HIReloc))
                doRelaxationGOT(*CurrentReloc);
            } else {
              doRelaxationPC(CurrentReloc, GP);
            }
            break;
          }
          case llvm::ELF::R_RISCV_GOT_HI20:
            if (allGOTLOsRelaxable(*CurrentReloc))
              doRelaxationGOT(*CurrentReloc);
            break;
          }
          break;
        case RELAXATION_LUI:
          switch (type) {
          case llvm::ELF::R_RISCV_LO12_S:
          case llvm::ELF::R_RISCV_LO12_I:
          case llvm::ELF::R_RISCV_HI20:
            doRelaxationLui(CurrentReloc, GP);
            break;
          case ELF::riscv::internal::R_RISCV_QC_E_32: {
            bool relaxed = false;
            if (Relocation *AccessReloc = getBaseReloc(*CurrentReloc)) {
              if (hasRelax(*AccessReloc)) {
                if (AccessReloc->getType() ==
                    ELF::riscv::internal::R_RISCV_QC_ACCESS_32)
                  relaxed =
                      doRelaxationQCAccess32(CurrentReloc, AccessReloc, GP);
                else if (AccessReloc->getType() ==
                         ELF::riscv::internal::R_RISCV_QC_ACCESS_16)
                  relaxed =
                      doRelaxationQCAccess16(CurrentReloc, AccessReloc, GP);
              }
            }
            if (!relaxed)
              doRelaxationQCELi(CurrentReloc, GP);
            break;
          }
          }
          break;
        }
      } // for all relocations
      if (!getConfig().getDiagEngine()->diagnose()) {
        getModule().setFailure(true);
        Finished = true;
        return;
      }
    } // for all relocation section
  }

  // On RISC-V, relaxation consists of a fixed number of passes, except
  // R_RISCV_ALIGN will cause another empty pass if it made changes.
  if (RelaxationPass < llvm::ELF::R_RISCV_ALIGN)
    Finished = false;
}

bool RISCVLDBackend::verifyAndRollbackCallRelaxations() {
  bool AnyDropped = false;
  for (CallRelaxRecord &Rec : CallRelaxRecords) {
    if (Rec.Dropped)
      continue;
    Relocation *Reloc = Rec.Reloc;
    RegionFragmentEx *Region = Rec.Region;

    Relocator::DWord S = getSymbolValuePLT(*Reloc);
    Relocator::DWord A = Reloc->getAddend();
    Relocator::DWord P = Reloc->place(getModule(), getConfig());
    int64_t X = static_cast<int64_t>(S + A - P);

    bool Fits = (Rec.Kind == RelaxKind::CallToCJ) ? llvm::isInt<12>(X)
                                                  : llvm::isInt<21>(X);
    if (Fits)
      continue;

    // Nothing to restore: the edit was never applied.
    Region->dropEdit(Reloc);
    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::relax_call_rolled_back)
          << (Rec.Kind == RelaxKind::CallToCJ ? "RISCV_CALL_C" : "RISCV_CALL")
          << Reloc->getSymInfo()->getNameData()
          << Region->getOwningSection()->getName()
          << llvm::utohexstr(
                 Region->mapOffset(Reloc->getTargetRef()->getOffset()), true)
          << Region->getOwningSection()
                 ->getInputFile()
                 ->getInput()
                 ->decoratedPath();
    Rec.Dropped = true;
    AnyDropped = true;
  }
  return AnyDropped;
}

bool RISCVLDBackend::verifyAndRollbackGPRelaxations() {
  bool AnyDropped = false;
  Relocator::DWord GP = 0;
  if (GlobalPointerSymbol)
    GP = GlobalPointerSymbol->getValue();
  for (GPRelaxRecord &Rec : GPRelaxRecords) {
    if (Rec.Dropped)
      continue;
    Relocation *HIReloc = Rec.HIReloc;
    Relocator::DWord S = getSymbolValuePLT(*HIReloc);
    Relocator::DWord A = HIReloc->getAddend();
    size_t SymbolSize = HIReloc->getSymInfo()->getOutputSymbol()->getSize();
    Fragment *Frag = HIReloc->getTargetRef()->getFragment();

    bool Fits =
        Rec.Kind == RelaxKind::ZeroPage
            ? (S != 0 && llvm::isInt<12>(static_cast<int64_t>(S + A)))
            : (GP != 0 && fitsInGP<12>(GP, S + A, Frag,
                                       HIReloc->targetSection(), SymbolSize));
    if (Fits)
      continue;

    // Nothing to restore: the edit was never applied.
    Rec.Region->dropEdit(Rec.EditReloc);
    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::relax_gp_rolled_back)
          << (Rec.Kind == RelaxKind::PcGp
                  ? "RISCV_PC_GP"
                  : (Rec.Kind == RelaxKind::ZeroPage ? "RISCV_LUI_ZERO"
                                                     : "RISCV_LUI_GP"))
          << Rec.EditReloc->getSymInfo()->getNameData()
          << Rec.Region->getOwningSection()->getName()
          << llvm::utohexstr(Rec.Region->mapOffset(
                                 Rec.EditReloc->getTargetRef()->getOffset()),
                             true)
          << Rec.Region->getOwningSection()
                 ->getInputFile()
                 ->getInput()
                 ->decoratedPath();
    Rec.Dropped = true;
    AnyDropped = true;
  }
  return AnyDropped;
}

void RISCVLDBackend::undoAlignRelaxations() {
  for (Relocation *Reloc : AppliedAlignRelocs) {
    auto *Region =
        llvm::dyn_cast<RegionFragmentEx>(Reloc->getTargetRef()->getFragment());
    if (!Region)
      continue;
    RelaxEdit *E = Region->getPendingEdit(Reloc);
    uint32_t NopBytes = E->NopBytes;
    uint32_t DeleteBytes = E->DeleteBytes;
    Region->dropEdit(Reloc);
    Reloc->setType(llvm::ELF::R_RISCV_ALIGN);
    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::relax_align_undone)
          << "RISCV_ALIGN" << NopBytes << DeleteBytes
          << Region->getOwningSection()->getName()
          << llvm::utohexstr(
                 Region->mapOffset(Reloc->getTargetRef()->getOffset()), true)
          << Region->getOwningSection()
                 ->getInputFile()
                 ->getInput()
                 ->decoratedPath();
  }
  AppliedAlignRelocs.clear();
}

void RISCVLDBackend::postRelax(bool &Finished) {
  Finished = true;

  if (PostRelaxNeedsAlignRedecision) {
    bool Dummy;
    mayBeRelax(RELAXATION_ALIGN, Dummy);
    PostRelaxNeedsAlignRedecision = false;
  }

  // Rolling back a relaxation can invalidate an ALIGN decision, so settle
  // both against each other before committing anything for real. Each round
  // that finds a mismatch permanently drops at least one candidate (Dropped
  // is sticky), so settling can never take more rounds than there are
  // candidates to drop; one extra round confirms the final state is clean.
  size_t MaxRounds = CallRelaxRecords.size() + GPRelaxRecords.size() + 1;
  if (static_cast<size_t>(PostRelaxRounds) >= MaxRounds) {
    getConfig().raise(Diag::riscv_relaxation_error);
    return;
  }
  ++PostRelaxRounds;
  bool AnyDropped = verifyAndRollbackCallRelaxations();
  AnyDropped |= verifyAndRollbackGPRelaxations();
  if (AnyDropped) {
    undoAlignRelaxations();
    PostRelaxNeedsAlignRedecision = true;
    PostRelaxLayoutChanged = true;
    Finished = false;
    return;
  }

  if (PostRelaxLayoutChanged) {
    // ALIGN's last decision changed section sizes; sync program headers
    // once more before committing.
    PostRelaxLayoutChanged = false;
    Finished = false;
    return;
  }

  for (RegionFragmentEx *Frag : FragmentsWithPendingRelaxEdits) {
    // Some direct branches have no relocation describing their target, so
    // relocation application cannot adjust their encoded displacement after
    // ILUT deletions. Repair these branches for existing objects as well as
    // objects from assemblers that omit these relocations. Relocated branches
    // receive their final displacement during normal relocation application.
    if (RISCVILUTFragment::hasPendingILUTEdit(*Frag) &&
        !RISCVILUTFragment::fixupPCRelativeInstructions(*Frag)) {
      getConfig().raise(Diag::riscv_relaxation_error);
      getModule().setFailure(true);
      return;
    }
    Frag->commitRelaxEdits();
  }
  FragmentsWithPendingRelaxEdits.clear();
}

/// finalizeSymbol - finalize the symbol value
bool RISCVLDBackend::finalizeTargetSymbols() {
  for (auto &I : LabeledSymbols)
    getModule().getLinker()->getObjLinker()->finalizeSymbolValue(I);

  ELFSegment *attr_segment =
      getELFSegmentTable().find(llvm::ELF::PT_RISCV_ATTRIBUTES);
  if (attr_segment)
    attr_segment->setMemsz(0);

  if (getConfig().isLinkPartial())
    return true;

  return true;
}

void RISCVLDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

bool RISCVLDBackend::validateArchOpts() const {
  return checkABIStr(getConfig().getOptions().getABIString());
}

bool RISCVLDBackend::checkABIStr(llvm::StringRef Abi) const {
  // Valid strings for abi in RV32: ilp32, ilp32d, ilp32f and optional
  // 'c' with each of these.
  bool HasError = false;
  size_t idx = 0;
  if (Abi.size() < 5 || !Abi.starts_with("ilp32")) {
    HasError = true;
  } else {
    Abi = Abi.drop_front(5);
    idx = 5;
  }
  while (idx < Abi.size() && !HasError) {
    switch (*(Abi.data() + idx)) {
    case 'c':
    case 'd':
    case 'f':
      idx++;
      break;
    default:
      HasError = true;
      break;
    }
  }
  if (HasError) {
    getConfig().raise(Diag::unsupported_abi) << Abi;
    return false;
  }
  return true;
}

bool RISCVLDBackend::handleRelocation(ELFSection *RelocSection,
                                      Relocation::Type RelocType,
                                      LDSymbol &Symbol, uint32_t RelocOffset,
                                      Relocation::Address Addend) {
  if (getConfig().isLinkPartial())
    return false;
  if (SectionRelocMap.find(RelocSection) == SectionRelocMap.end())
    SectionRelocMap[RelocSection];

  switch (RelocType) {
  case llvm::ELF::R_RISCV_TLS_DTPREL32:
  case llvm::ELF::R_RISCV_TLS_DTPREL64:
  case llvm::ELF::R_RISCV_TLS_TPREL32:
  case llvm::ELF::R_RISCV_TLS_TPREL64: {
    getConfig().raise(Diag::unsupported_rv_reloc)
        << getRISCVRelocName(RelocType) << Symbol.getNameData()
        << RelocSection->getOriginalInput()->getInput()->decoratedPath();
    getModule().setFailure(true);
    return false;
  }

  // R_RISCV_RELAX is a different beast. It has proper r_offset but has no
  // symbol. It is a simple placeholder to relaxation hint. Other hints have
  // real symbols but not this one. We need to map it to null, otherwise
  // --emit relocs will not find symbol in index map.
  case llvm::ELF::R_RISCV_RELAX: {
    Relocation *Reloc =
        IRBuilder::addRelocation(getRelocator(), RelocSection, RelocType,
                                 *(LDSymbol::null()), RelocOffset, Addend);
    RelocSection->addRelocation(Reloc);
    return true;
  }

  case llvm::ELF::R_RISCV_SUB_ULEB128:
  case llvm::ELF::R_RISCV_32:
  case llvm::ELF::R_RISCV_64:
  case llvm::ELF::R_RISCV_ADD8:
  case llvm::ELF::R_RISCV_ADD16:
  case llvm::ELF::R_RISCV_ADD32:
  case llvm::ELF::R_RISCV_ADD64:
  case llvm::ELF::R_RISCV_SUB8:
  case llvm::ELF::R_RISCV_SUB16:
  case llvm::ELF::R_RISCV_SUB32:
  case llvm::ELF::R_RISCV_SUB64:
  case llvm::ELF::R_RISCV_SUB6:
  case llvm::ELF::R_RISCV_SET6:
  case llvm::ELF::R_RISCV_SET8:
  case llvm::ELF::R_RISCV_SET16:
  case llvm::ELF::R_RISCV_SET32:
  case llvm::ELF::R_RISCV_SET_ULEB128: {
    Relocation *Reloc = IRBuilder::addRelocation(
        getRelocator(), RelocSection, RelocType, Symbol, RelocOffset, Addend);
    RelocSection->addRelocation(Reloc);
    std::unordered_map<uint32_t, Relocation *> &RelocMap =
        SectionRelocMap[RelocSection];
    auto OffsetToReloc = RelocMap.find(RelocOffset);
    if (OffsetToReloc == RelocMap.end())
      RelocMap.insert(std::make_pair(RelocOffset, Reloc));
    else
      GroupRelocs.insert(std::make_pair(Reloc, OffsetToReloc->second));
    return true;
  }
  // R_RISCV_PCREL_LO*, R_RISCV_GOT_HI20, and TLSDESC relocations must have an
  // addend of zero. Ignore non-zero addends and warn.
  case llvm::ELF::R_RISCV_PCREL_LO12_I:
  case llvm::ELF::R_RISCV_PCREL_LO12_S:
  case llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12:
  case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
  case llvm::ELF::R_RISCV_TLSDESC_CALL:
  case llvm::ELF::R_RISCV_GOT_HI20: {
    if (Addend) {
      getConfig().raise(Diag::warn_ignore_reloc_addend)
          << Symbol.getNameData() << getRISCVRelocName(RelocType)
          << RelocSection->getOriginalInput()->getInput()->decoratedPath();
      Addend = 0;
    }
    Relocation *Reloc = IRBuilder::addRelocation(
        getRelocator(), RelocSection, RelocType, Symbol, RelocOffset, Addend);
    if (Reloc)
      RelocSection->addRelocation(Reloc);
    return true;
  }
  default: {
    using namespace eld::ELF::riscv;

    // Handle R_RISCV_CUSTOM<n> relocations with their paired R_RISCV_VENDOR
    // relocation - by trying to find the relevant vendor symbol, and using
    // that to translate them into their relevant internal relocation type.
    if (RelocType >= internal::FirstNonstandardRelocation &&
        RelocType <= internal::LastNonstandardRelocation) {
      // The internal list of relocations is not sorted yet, scan the whole
      // list.
      auto RI = std::find_if(
          RelocSection->getRelocations().begin(),
          RelocSection->getRelocations().end(), [&](Relocation *R) {
            return R->getType() == llvm::ELF::R_RISCV_VENDOR &&
                   !R->getTargetRef()->isNull() &&
                   R->getTargetRef()->getOffset() == RelocOffset;
          });
      if (RI == RelocSection->getRelocations().end()) {
        // The ABI requires that R_RISCV_VENDOR precedes any R_RISCV_CUSTOM<n>
        // Relocation.
        getConfig().raise(Diag::error_rv_vendor_not_found)
            << getRISCVRelocName(RelocType)
            << RelocSection->getOriginalInput()->getInput()->decoratedPath();
        getModule().setFailure(true);
        return false;
      }

      Relocation *VendorReloc = *RI;
      std::string VendorSymbol = VendorReloc->getSymInfo()->getName().str();
      auto [VendorOffset, VendorFirst, VendorLast] =
          llvm::StringSwitch<std::tuple<uint32_t, uint32_t, uint32_t>>(
              VendorSymbol)
              .Case("QUALCOMM", {internal::QUALCOMMVendorRelocationOffset,
                                 internal::FirstQUALCOMMVendorRelocation,
                                 internal::LastQUALCOMMVendorRelocation})
              .Default({0, 0, 0});

      // Check if we support this vendor at all
      if (VendorOffset == 0) {
        getConfig().raise(Diag::error_rv_unknown_vendor_symbol)
            << VendorSymbol << getRISCVRelocName(RelocType)
            << RelocSection->getOriginalInput()->getInput()->decoratedPath();
        getModule().setFailure(true);
        return false;
      }

      Relocation::Type InternalType = RelocType + VendorOffset;

      // Check if it's an internal vendor relocation we support
      if ((InternalType < VendorFirst) || (VendorLast < InternalType)) {
        // This uses the original (not vendor) relocation name
        getConfig().raise(Diag::error_rv_unknown_vendor_relocation)
            << VendorSymbol << getRISCVRelocName(RelocType)
            << RelocSection->getOriginalInput()->getInput()->decoratedPath();
        getModule().setFailure(true);
        return false;
      }

      // Allow custom handling of vendor relocations (using the internal type)
      if (handleVendorRelocation(RelocSection, InternalType, Symbol,
                                 RelocOffset, Addend))
        return true;

      // Add a relocation using the internal type
      Relocation *InternalReloc =
          IRBuilder::addRelocation(getRelocator(), RelocSection, InternalType,
                                   Symbol, RelocOffset, Addend);
      RelocSection->addRelocation(InternalReloc);
      return true;
    }
    break;
  }
  }
  return false;
}

bool RISCVLDBackend::handlePendingRelocations(ELFSection *Section) {

  std::optional<Relocation *> LastRelocationVisited;
  std::optional<Relocation *> LastSetUleb128RelocationVisited;

  for (auto &Relocation : Section->getRelocations()) {
    switch (Relocation->getType()) {
    case llvm::ELF::R_RISCV_SUB_ULEB128:
      if (!LastRelocationVisited ||
          ((LastRelocationVisited.value()->getType() !=
            llvm::ELF::R_RISCV_SET_ULEB128) ||
           (LastRelocationVisited.value()->getOffset() !=
            Relocation->getOffset()))) {
        getConfig().raise(Diag::error_relocation_not_paired)
            << Section->getOriginalInput()->getInput()->decoratedPath()
            << Section->getName() << Relocation->getOffset()
            << getRISCVRelocName(Relocation->getType())
            << "R_RISCV_SET_ULEB128";
        return false;
      }
      LastRelocationVisited.reset();
      LastSetUleb128RelocationVisited.reset();
      break;
    case llvm::ELF::R_RISCV_SET_ULEB128:
      LastSetUleb128RelocationVisited = Relocation;
      LLVM_FALLTHROUGH;
    default:
      LastRelocationVisited = Relocation;
      break;
    }
  }

  if (LastSetUleb128RelocationVisited) {
    getConfig().raise(Diag::error_relocation_not_paired)
        << Section->getOriginalInput()->getInput()->decoratedPath()
        << Section->getName()
        << LastSetUleb128RelocationVisited.value()->getOffset()
        << getRISCVRelocName(LastSetUleb128RelocationVisited.value()->getType())
        << "R_RISCV_SUB_ULEB128";
    return false;
  }

  // Sort the relocation table in offset order to quickly find a relocation at
  // the offset, or by the symbol offset. This is needed for several reasons:
  // find out which relocations are relaxable, find the correponding HI20
  // relocation for some LO12, and for "group relocation".
  std::stable_sort(Section->getRelocations().begin(),
                   Section->getRelocations().end(),
                   [](Relocation *A, Relocation *B) {
                     return A->getOffset() < B->getOffset();
                   });

  // Skip HI20/LO12 pairing, R_RISCV_RELAX marking, and vendor relocation
  // grouping under -r.
  if (getConfig().isLinkPartial())
    return true;

  struct Less {
    bool operator()(const Relocation *X, uint64_t Y) const {
      return !X->getTargetRef()->isNull() && X->getTargetRef()->getOffset() < Y;
    }
    bool operator()(uint64_t X, const Relocation *Y) const {
      return Y->getTargetRef()->isNull() || X < Y->getTargetRef()->getOffset();
    }
  };

  // Iterate over groups of relocations with equal offsets.
  llvm::SmallVectorImpl<Relocation *>::iterator RI;
  for (auto GroupI = Section->getRelocations().begin();
       GroupI != Section->getRelocations().end(); GroupI = RI) {
    uint64_t Offset = (*GroupI)->getOffset();

    // Iterate over relocations within a group.
    for (RI = GroupI;
         RI != Section->getRelocations().end() && (*RI)->getOffset() == Offset;
         ++RI) {
      Relocation *R = *RI;

      if (R->getType() == llvm::ELF::R_RISCV_RELAX) {
        if (RI != GroupI)
          RelocsWithRelax.insert(*(RI - 1));
        continue;
      }

      switch (R->getType()) {
      // R_RISCV_PCREL_LO* and TLSDESC relocations have the corresponding HI
      // reloc as the syminfo, we need to find out the actual target by
      // inspecting this reloc and set the appropriate relocation.
      case llvm::ELF::R_RISCV_PCREL_LO12_I:
      case llvm::ELF::R_RISCV_PCREL_LO12_S:
      case llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12:
      case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
      case llvm::ELF::R_RISCV_TLSDESC_CALL: {
        bool IsPCRel = R->getType() == llvm::ELF::R_RISCV_PCREL_LO12_I ||
                       R->getType() == llvm::ELF::R_RISCV_PCREL_LO12_S;
        uint64_t HiOffset = R->getSymInfo()->getOutputSymbol()->getValue();
        auto HiRelocRange =
            std::equal_range(Section->getRelocations().begin(),
                             Section->getRelocations().end(), HiOffset, Less());

        Relocation *HiReloc = nullptr;
        for (auto HiRI = HiRelocRange.first; HiRI != HiRelocRange.second;
             ++HiRI) {
          if ((IsPCRel &&
               ((*HiRI)->getType() == llvm::ELF::R_RISCV_PCREL_HI20 ||
                (*HiRI)->getType() == llvm::ELF::R_RISCV_GOT_HI20 ||
                (*HiRI)->getType() == llvm::ELF::R_RISCV_TLS_GD_HI20 ||
                (*HiRI)->getType() == llvm::ELF::R_RISCV_TLS_GOT_HI20)) ||
              (!IsPCRel &&
               (*HiRI)->getType() == llvm::ELF::R_RISCV_TLSDESC_HI20)) {
            HiReloc = *HiRI;
            break;
          }
        }
        if (!HiReloc) {
          getConfig().raise(Diag::rv_hi20_not_found)
              << R->getSymInfo()->getOutputSymbol()->getNameData()
              << getRISCVRelocName(R->getType())
              << Section->getOriginalInput()->getInput()->decoratedPath();
          getModule().setFailure(true);
          return false;
        }

        R->setSymInfo(HiReloc->getSymInfo());
        BaseRelocs[R] = HiReloc;
        BaseRelocRefs[HiReloc].push_back(R);

        if (IsPCRel && Offset < HiOffset) {
          // Disable GP Relaxation for this pair to mimic GNU
          DisableGPRelocs.insert(R);
          DisableGPRelocs.insert(HiReloc);
        }
        break;
      }
      case ELF::riscv::internal::R_RISCV_QC_E_32: {
        // R_RISCV_QC_E_32 is special as in addition to knowing if it is
        // relaxable, we need to distinguish between 32-bit and 16-bit types of
        // relaxation based on the "access" relocation type. We reuse
        // baseRelocs to store the pointer to the access relocation.
        // We look for the access relocation after loading all the relocations
        // because it is at a higher offset and usually follows the original
        // one in the list.
        uint64_t AccessOffset = Offset + 6;
        auto AccessRelocRange = std::equal_range(
            Section->getRelocations().begin(), Section->getRelocations().end(),
            AccessOffset, Less());
        if (AccessRelocRange.first != AccessRelocRange.second) {
          for (auto AccessRI = AccessRelocRange.first + 1;
               AccessRI != AccessRelocRange.second; ++AccessRI) {
            if ((*AccessRI)->getType() ==
                    ELF::riscv::internal::R_RISCV_QC_ACCESS_32 ||
                (*AccessRI)->getType() ==
                    ELF::riscv::internal::R_RISCV_QC_ACCESS_16) {
              BaseRelocs[R] = *AccessRI;
              break;
            }
          }
        }
        break;
      }
      }
    }
  }

  return true;
}

bool RISCVLDBackend::handleVendorRelocation(ELFSection *RelocSection,
                                            Relocation::Type RelocType,
                                            LDSymbol &Symbol,
                                            uint32_t RelocOffset,
                                            Relocation::Address Addend) {
  using namespace eld::ELF::riscv;
  assert((internal::FirstInternalRelocation <= RelocType) &&
         (RelocType <= internal::LastInternalRelocation) &&
         "handleVendorRelocation should only be called with internal "
         "relocation types");

  return false;
}

Relocation::Type RISCVLDBackend::getRemappedInternalRelocationType(
    Relocation::Type RelocType) const {
  using namespace eld::ELF::riscv;

  // Valid public relocations are left alone.
  if (RelocType <= internal::LastPublicRelocation)
    return RelocType;

  // Qualcomm vendor relocations are mapped back to R_RISCV_CUSTOM<N>.
  if ((internal::FirstQUALCOMMVendorRelocation <= RelocType) &&
      (RelocType <= internal::LastQUALCOMMVendorRelocation))
    return RelocType - internal::QUALCOMMVendorRelocationOffset;

  // All other internal relocations are mapped to R_RISCV_NONE as we have no
  // better information.
  return llvm::ELF::R_RISCV_NONE;
}

void RISCVLDBackend::doPreLayout() {
  SmallDataSection = getModule().getScript().getSectionMap().find(".sdata");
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

void RISCVLDBackend::evaluateTargetSymbolsBeforeRelaxation() {
  if (getModule().getScript().getLinkerScriptHasSectionsCommand()) {
    if (GlobalPointerSymbol) {
      auto F = SymbolToSection.find(GlobalPointerSymbol);
      if (F != SymbolToSection.end())
        GlobalPointerSection = F->second;
    }
    return;
  }

  if (GlobalPointerSymbol) {
    GlobalPointerSection = SmallDataSection;
    if (SmallDataSection)
      GlobalPointerSymbol->setValue(SmallDataSection->getAddr() + 0x800);
    if (getModule().getPrinter()->isVerbose())
      getConfig().raise(Diag::set_symbol)
          << GlobalPointerSymbol->str() << GlobalPointerSymbol->getValue();
    if (GlobalPointerSymbol) {
      GlobalPointerSymbol->getResolveInfo()->setBinding(ResolveInfo::Global);
      addSectionInfo(GlobalPointerSymbol, SmallDataSection);
    }
  }
}

void RISCVLDBackend::defineGOTSymbol(Fragment &InputFragment) {
  // define symbol _GLOBAL_OFFSET_TABLE_
  auto SymbolName = "_GLOBAL_OFFSET_TABLE_";
  if (getGOTSymbol()) {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Unresolve>(
                InputFragment.getOwningSection()->getInputFile(), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                make<FragmentRef>(InputFragment, 0x0), ResolveInfo::Hidden);
  } else {
    GOTSymbol =
        getModule()
            .getIRBuilder()
            ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
                InputFragment.getOwningSection()->getInputFile(), SymbolName,
                ResolveInfo::Object, ResolveInfo::Define, ResolveInfo::Local,
                0x0, // size
                0x0, // value
                make<FragmentRef>(InputFragment, 0x0), ResolveInfo::Hidden);
  }
  if (LDSymbol *GOTSymbol = getGOTSymbol())
    GOTSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(SymbolName))
    getConfig().raise(Diag::target_specific_symbol) << SymbolName;
}

bool RISCVLDBackend::finalizeScanRelocations() {
  Fragment *frag = nullptr;
  if (auto *GOT = getGOT())
    if (GOT->hasSectionData())
      frag = *GOT->getFragmentList().begin();
  if (frag)
    defineGOTSymbol(*frag);

  if (!getConfig().isStaticLink())
    return true;

  bool Is32Bits = getConfig().getTargetOptions().is32Bits();

  if (!getPLT())
    return true;

  for (Fragment *F : getPLT()->getFragmentList()) {
    auto *plt = llvm::dyn_cast<RISCVPLT>(F);
    if (!plt)
      continue;
    ResolveInfo *SymInfo = plt->getSymInfo();
    if (!SymInfo || !SymInfo->isIFunc() || !SymInfo->hasIFuncDirectRef() ||
        !SymInfo->hasIFuncNeedsGOT())
      continue;

    RISCVGOT *G = createGOT(GOT::GOTType::Regular, SymInfo);

    FragmentRef *PLTFragRef = make<FragmentRef>(*plt, 0);
    Relocation *r = Relocation::Create(
        Is32Bits ? llvm::ELF::R_RISCV_32 : llvm::ELF::R_RISCV_64,
        Is32Bits ? 32 : 64, make<FragmentRef>(*G, 0), 0);
    getGOT()->addRelocation(r);
    r->modifyRelocationFragmentRef(PLTFragRef);

    recordGOT(SymInfo, G);
    SymInfo->setReserved(SymInfo->reserved() | Relocator::ReserveGOT);
  }
  return true;
}

// Create GOT entry.
RISCVGOT *RISCVLDBackend::createGOT(GOT::GOTType T, ResolveInfo *R) {

  traceGOTCreation(T, R);
  // If we are creating a GOT, always create a .got.plt.
  if (!getGOTPLT()->hasFragments()) {
    LDSymbol *Dynamic = getModule().getNamePool().findSymbol("_DYNAMIC");
    // TODO: This should be GOT0, not GOTPLT0.
    RISCVGOT::CreateGOT0(getGOT(),
                         Dynamic ? Dynamic->getResolveInfo() : nullptr,
                         getConfig().getTargetOptions().is32Bits());
    RISCVGOT::CreateGOTPLT0(getGOTPLT(), nullptr,
                            getConfig().getTargetOptions().is32Bits());
  }

  RISCVGOT *G = nullptr;
  bool GOT = true;
  switch (T) {
  case GOT::Regular:
    G = RISCVGOT::Create(getGOT(), R,
                         getConfig().getTargetOptions().is32Bits());
    break;
  case GOT::GOTPLT0:
    G = llvm::dyn_cast<RISCVGOT>(*getGOTPLT()->getFragmentList().begin());
    GOT = false;
    break;
  case GOT::GOTPLTN: {
    G = RISCVGOT::CreateGOTPLTN(getGOTPLT(), R,
                                getConfig().getTargetOptions().is32Bits());
    GOT = false;
    break;
  }
  case GOT::TLS_GD: {
    G = RISCVGOT::CreateGD(getGOT(), R,
                           getConfig().getTargetOptions().is32Bits());
    break;
  }
  case GOT::TLS_LD:
    // TODO: Apparently, this case is called either from getTLSModuleID (for a
    // unique slot) or from R_RISCV_TLS_GD_HI20 relocation (per relocation).
    // Handle both cases for now, but this may need to be double checked.
    G = RISCVGOT::CreateLD(getGOT(), R,
                           getConfig().getTargetOptions().is32Bits());
    break;
  case GOT::TLS_IE:
    G = RISCVGOT::CreateIE(getGOT(), R,
                           getConfig().getTargetOptions().is32Bits());
    break;
  case GOT::TLS_DESC:
    G = RISCVGOT::CreateTLSDESC(getGOTPLT(), R,
                                getConfig().getTargetOptions().is32Bits());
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
void RISCVLDBackend::recordGOT(ResolveInfo *I, RISCVGOT *G) {
  GOTEntries[I] = G;
}

// Record GOTPLT entry.
void RISCVLDBackend::recordGOTPLT(ResolveInfo *I, RISCVGOT *G) {
  GOTPLTEntries[I] = G;
}

// Find an entry in the GOT.
RISCVGOT *RISCVLDBackend::findEntryInGOT(ResolveInfo *I) const {
  auto Entry = GOTEntries.find(I);
  if (Entry == GOTEntries.end())
    return nullptr;
  return Entry->second;
}

// Create PLT entry.
RISCVPLT *RISCVLDBackend::createPLT(ResolveInfo *R, bool IsIRelative) {
  bool Is32Bits = getConfig().getTargetOptions().is32Bits();
  tracePLTCreation(R);

  reportErrorIfPLTIsDiscarded(R);

  // PLT0 must be created before the first PLTN since insertion order into the
  // shared .plt is emission order.
  bool NeedsLazy = !getConfig().getOptions().hasNow();
  if (NeedsLazy && !getPLT()->hasFragments())
    RISCVPLT::CreatePLT0(*this, createGOT(GOT::GOTPLT0, nullptr), getPLT(),
                         Is32Bits);

  RISCVGOT *G = createGOT(GOT::GOTPLTN, R);
  RISCVPLT *P = RISCVPLT::CreatePLTN(G, getPLT(), R, Is32Bits);
  recordPLT(R, P);
  if (NeedsLazy) {
    // Create a static relocation to the PLT0 fragment.
    Relocation *r0 = Relocation::Create(
        Is32Bits ? llvm::ELF::R_RISCV_32 : llvm::ELF::R_RISCV_64,
        Is32Bits ? 32 : 64, make<FragmentRef>(*G));
    r0->modifyRelocationFragmentRef(
        make<FragmentRef>(**getPLT()->getFragmentList().begin()));
    getGOTPLT()->addRelocation(r0);
  }

  Relocation::Type RelocType = (IsIRelative ? llvm::ELF::R_RISCV_IRELATIVE
                                            : llvm::ELF::R_RISCV_JUMP_SLOT);
  // Create a dynamic relocation for the GOTPLT slot.
  Relocation *DynRel =
      Relocation::Create(RelocType, Is32Bits ? 32 : 64, make<FragmentRef>(*G));
  DynRel->setSymInfo(R);
  getRelaPLT()->addRelocation(DynRel);
  return P;
}

// Record PLT entry
void RISCVLDBackend::recordPLT(ResolveInfo *I, RISCVPLT *P) {
  PLTEntries[I] = P;
}

// Find an entry in the PLT
RISCVPLT *RISCVLDBackend::findEntryInPLT(ResolveInfo *I) const {
  auto Entry = PLTEntries.find(I);
  if (Entry == PLTEntries.end())
    return nullptr;
  return Entry->second;
}

void RISCVLDBackend::reserveTargetDynamicEntries() {
  getDynamicTable()->reserveOne(llvm::ELF::DT_RELACOUNT);
}

void RISCVLDBackend::applyTargetDynamicEntries() {
  uint32_t RelaCount = 0;
  for (auto &it : getRelaDyn()->getRelocations()) {
    if ((*it).getType() == llvm::ELF::R_RISCV_RELATIVE)
      RelaCount++;
  }
  getDynamicTable()->applyOne(llvm::ELF::DT_RELACOUNT, RelaCount);
}

std::optional<bool>
RISCVLDBackend::shouldProcessSectionForGC(const ELFSection &Sec) const {
  if (Sec.getType() == llvm::ELF::SHT_RISCV_ATTRIBUTES)
    return false;
  return GNULDBackend::shouldProcessSectionForGC(Sec);
}

unsigned int
RISCVLDBackend::getTargetSectionOrder(const ELFSection &SectionHeader) const {
  if (getModule().getScript().getLinkerScriptHasSectionsCommand())
    return SHO_UNDEFINED;

  if (!getConfig().isLinkPartial()) {
    if (SectionHeader.getName() == ".got") {
      if (getConfig().getOptions().hasNow())
        return SHO_RELRO;
      return SHO_NON_RELRO_FIRST;
    }

    if (SectionHeader.getName() == ".got.plt") {
      if (getConfig().getOptions().hasNow())
        return SHO_RELRO;
      return SHO_NON_RELRO_FIRST;
    }

    if (SectionHeader.getName() == ".plt")
      return SHO_PLT;
  }

  if (SectionHeader.getName() == ".sdata")
    return SHO_SMALL_DATA;

  return SHO_UNDEFINED;
}

void RISCVLDBackend::recordRelaxationStats(ELFSection &Section,
                                           size_t NumBytesDeleted,
                                           size_t NumBytesNotDeleted) {
  OutputSectionEntry *O = Section.getOutputSection();
  eld::LayoutInfo *P = getModule().getLayoutInfo();
  LinkStats *R = Stats[O];
  if (!ModuleStats) {
    ModuleStats = eld::make<RISCVRelaxationStats>();
    if (P)
      P->registerStats(&getModule(), ModuleStats);
  }
  if (!R) {
    R = eld::make<RISCVRelaxationStats>();
    Stats[O] = R;
    if (P)
      getModule().getLayoutInfo()->registerStats(O, R);
  }
  llvm::dyn_cast<RISCVRelaxationStats>(R)->addBytesDeleted(NumBytesDeleted);
  ModuleStats->addBytesDeleted(NumBytesDeleted);
  llvm::dyn_cast<RISCVRelaxationStats>(R)->addBytesNotDeleted(
      NumBytesNotDeleted);
  ModuleStats->addBytesNotDeleted(NumBytesNotDeleted);
}

/// doCreateProgramHdrs - backend can implement this function to create the
/// target-dependent segments
void RISCVLDBackend::doCreateProgramHdrs() {
  ELFSection *attr =
      getModule().getScript().getSectionMap().find(".riscv.attributes");
  if (!attr || !attr->getSize())
    return;
  ELFSegment *attr_seg = make<ELFSegment>(llvm::ELF::PT_RISCV_ATTRIBUTES, 0);
  getELFSegmentTable().addSegment(attr_seg);
  attr_seg->setAlign(1);
  attr_seg->append(attr->getOutputSection());
}

int RISCVLDBackend::getNumReservedSegments() const {
  ELFSegment *attr_segment =
      getELFSegmentTable().find(llvm::ELF::PT_RISCV_ATTRIBUTES);
  if (attr_segment)
    return GNULDBackend::getNumReservedSegments();
  int NumReservedSegments = 0;
  ELFSection *attr =
      getModule().getScript().getSectionMap().find(".riscv.attributes");
  if (nullptr != attr && 0x0 != attr->getSize())
    ++NumReservedSegments;
  return NumReservedSegments + GNULDBackend::getNumReservedSegments();
}

void RISCVLDBackend::addTargetSpecificSegments() {
  ELFSegment *attr_segment =
      getELFSegmentTable().find(llvm::ELF::PT_RISCV_ATTRIBUTES);
  if (attr_segment)
    return;
  doCreateProgramHdrs();
}

void RISCVLDBackend::setDefaultConfigs() {
  GNULDBackend::setDefaultConfigs();
  if (getConfig().getOptions().getThreadsEnabled() &&
      !getConfig().isGlobalThreadingEnabled()) {
    getConfig().disableThreadOptions(
        LinkerConfig::EnableThreadsOpt::ApplyRelocations |
        LinkerConfig::EnableThreadsOpt::LinkerRelaxation);
  }
}

eld::Expected<void>
RISCVLDBackend::postProcessing(llvm::FileOutputBuffer &Output) {
  eld::Expected<void> ExpBasePostProcess = GNULDBackend::postProcessing(Output);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpBasePostProcess);
  for (auto &RelocPair : GroupRelocs) {
    const Relocation *RelocToProcess = RelocPair.first;
    if (RelocToProcess->getType() != llvm::ELF::R_RISCV_SUB_ULEB128)
      continue;
    FragmentRef::Offset Off = RelocToProcess->getTargetRef()->getOutputOffset(
        getModule(), getConfig());
    if (Off >= RelocToProcess->getTargetRef()->getOutputELFSection()->getSize())
      continue;
    size_t out_offset =
        RelocToProcess->getTargetRef()->getOutputELFSection()->getOffset() +
        Off;
    uint8_t *target_addr = Output.getBufferStart() + out_offset;
    if (!overwriteLEB128(target_addr, RelocToProcess->getTarget())) {
      /// FIXME: this is not the right error message:
      /// lld: error: overflow.o:(.alloc+0x8): ULEB128 value 128 exceeds
      /// available space; references 'w2'
      RelocToProcess->issueSignedOverflow(*getRelocator(), getConfig(),
                                          RelocToProcess->getTarget(), -1, -1);
    }
  }
  return {};
}

bool RISCVLDBackend::allGOTLOsRelaxable(const Relocation &HIReloc) const {
  const llvm::SmallVectorImpl<const Relocation *> *LORelocs =
      getBaseRelocRefs(HIReloc);
  if (!LORelocs || LORelocs->empty())
    return false;

  return llvm::all_of(*LORelocs, [&](const Relocation *R) {
    return ((R->getType() == llvm::ELF::R_RISCV_PCREL_LO12_I && hasRelax(*R)) ||
            relocWasGOTLoadRelaxed(R));
  });
}

namespace eld {

//===----------------------------------------------------------------------===//
/// createRISCVLDBackend - the help function to create corresponding
/// RISCVLDBackend
GNULDBackend *createRISCVLDBackend(LinkerConfig &Config, Module &LinkModule) {
  return make<RISCVLDBackend>(Config, LinkModule,
                              make<RISCVStandaloneInfo>(Config));
}

} // namespace eld

//===----------------------------------------------------------------------===//
// Force static initialization.
//===----------------------------------------------------------------------===//
extern "C" void ELDInitializeRISCVLDBackend() {
  // Register the linker backend
  eld::TargetRegistry::RegisterGNULDBackend(TheRISCV32Target,
                                            createRISCVLDBackend);
  eld::TargetRegistry::RegisterGNULDBackend(TheRISCV64Target,
                                            createRISCVLDBackend);
}
