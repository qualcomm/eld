//===- HexagonRelocator.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "HexagonRelocationFunctions.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/Resolver.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/DataTypes.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Target/Hexagon/HexagonRelocation.h"

namespace eld {
class DiagnosticEngine;
namespace {
//===--------------------------------------------------------------------===//
// Relocation Helper Functions
//===--------------------------------------------------------------------===//
/// helper_DynRel - Get an relocation entry in .rela.dyn
Relocation *helper_DynRel_init(ELFObjectFile *Obj, const Relocation *R,
                               ResolveInfo *Symbol, Fragment *F,
                               uint32_t Offset, Relocator::Type RelocationType,
                               HexagonLDBackend &B) {
  Relocation *RelaEntry = B.getRelaDyn()->createOneReloc();
  RelaEntry->setType(RelocationType);
  RelaEntry->setTargetRef(make<FragmentRef>(*F, Offset));
  RelaEntry->setSymInfo(Symbol);
  if (R)
    RelaEntry->setAddend(R->getAddend());

  // This is one insane thing, that we need to do. scanRelocations is called
  // rightly before merge sections, so any strings that are merged need to be
  // updated after merge is done to get the right symbol value. Lets record the
  // fact that we created a relative relocation for a relocation that may be
  // pointing to a merge string.
  if (RelocationType == llvm::ELF::R_HEX_RELATIVE && R) {
    B.recordRelativeReloc(RelaEntry, R);
  }
  return RelaEntry;
}
} // namespace

void HexagonRelocator::CreateGOTAbsolute(ELFObjectFile *Obj,
                                         const Relocation &RelocToProcess) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();

  // return if we already create GOT for this symbol
  if (rsym->reserved() & Relocator::ReserveGOT)
    return;
  rsym->setReserved(rsym->reserved() | Relocator::ReserveGOT);

  // Symbol needs GOT entry, reserve entry in .got
  HexagonGOT *G = getTarget().createGOT(GOT::Regular, rsym);

  // If the GOT is used in statically linked binaries,
  // the GOT entry is enough and no relocation is needed.
  if (getConfig().isStaticLink()) {
    if (!rsym->isWeakUndef() ||
        getTarget().isSectionMagicSymbol(rsym->getName()) ||
        getTarget().isStandardSymbol(rsym->getName()))
      G->setValueType(GOT::SymbolValue);
    return;
  }

  // A non-default-visibility weak undefined symbol resolves to 0; no dynamic
  // relocation needed.
  if ((rsym->isHidden() || rsym->isProtected()) && rsym->isWeakUndef())
    return;

  // If the symbol is not preemptible and we are not building an executable,
  // then try to use a relative reloc. We use a relative reloc if the symbol is
  // hidden otherwise.
  bool UseRelative =
      (rsym->isHidden() || (!getConfig().isNonPIEExecutable() &&
                            !getTarget().isSymbolPreemptible(*rsym)));
  helper_DynRel_init(Obj, &RelocToProcess, rsym, G, 0x0,
                     UseRelative ? llvm::ELF::R_HEX_RELATIVE
                                 : llvm::ELF::R_HEX_GLOB_DAT,
                     getTarget());
  if (UseRelative) {
    G->setValueType(GOT::SymbolValue);
  }
}

// TODO : implement optimizations
// Rewriting code is very hard in VLIW
// we set up got to have offset from TP (fill slots with value)
// then we call a stub instead of __tls_get_addr within the executable
void HexagonRelocator::CreateGOTGD(ELFObjectFile *Obj,
                                   const Relocation &RelocToProcess,
                                   bool Global) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();

  if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
    getConfig().raise(Diag::tls_non_tls_mix)
        << (int)RelocToProcess.getType()
        << RelocToProcess.getSymInfo()->getNameData();

  if (rsym->reserved() & Relocator::ReserveGOT)
    return;
  rsym->setReserved(rsym->reserved() | Relocator::ReserveGOT);

  if (getConfig().isStaticLink()) {
    getTarget().createTLSStub(HexagonTLSStub::GDtoIE);
    HexagonGOT *G = getTarget().createGOT(GOT::TLS_IE, rsym);
    G->setValueType(GOT::TLSStaticSymbolValue);
  } else {
    // set up a pair of got entries and a pair of dyn rel
    HexagonGOT *G = getTarget().createGOT(GOT::TLS_GD, rsym);
    // setup dyn rel for got entries against rsym
    helper_DynRel_init(Obj, &RelocToProcess, rsym, G->getFirst(), 0x0,
                       llvm::ELF::R_HEX_DTPMOD_32, getTarget());
    if (Global)
      helper_DynRel_init(Obj, &RelocToProcess, rsym, G->getNext(), 0x0,
                         llvm::ELF::R_HEX_DTPREL_32, getTarget());
    else
      // The second slot has the symbol value (TLS Offset).
      G->getNext()->setValueType(GOT::SymbolValue);
  }
}

void HexagonRelocator::CreateGOTIE(ELFObjectFile *Obj,
                                   const Relocation &RelocToProcess) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();

  if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
    getConfig().raise(Diag::tls_non_tls_mix)
        << (int)RelocToProcess.getType()
        << RelocToProcess.getSymInfo()->getNameData();

  getTarget().setHasStaticTLS();

  if (rsym->reserved() & Relocator::ReserveGOT)
    return;
  rsym->setReserved(rsym->reserved() | Relocator::ReserveGOT);

  // set up the got and the corresponding rel entry
  HexagonGOT *G = getTarget().createGOT(GOT::TLS_IE, rsym);
  if (getConfig().isStaticLink() || (getConfig().isBuildingExecutable() &&
                                     !getTarget().isSymbolPreemptible(*rsym)))
    G->setValueType(GOT::TLSStaticSymbolValue);
  else
    helper_DynRel_init(Obj, &RelocToProcess, rsym, G, 0x0,
                       llvm::ELF::R_HEX_TPREL_32, getTarget());
}

void HexagonRelocator::CreatePLT(ELFObjectFile *Obj,
                                 ResolveInfo *TargetDetails) {
  if (TargetDetails->reserved() & ReservePLT)
    return;
  getTarget().createPLT(TargetDetails);
  TargetDetails->setReserved(TargetDetails->reserved() | ReservePLT);
}

void HexagonRelocator::CreateTLSPLT(ELFObjectFile *Obj,
                                    Relocation &RelocToProcess,
                                    HexagonTLSStub::StubType StaticStub,
                                    HexagonTLSStub::StubType DynStub) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
    getConfig().raise(Diag::tls_non_tls_mix)
        << (int)RelocToProcess.getType()
        << RelocToProcess.getSymInfo()->getNameData();

  if (getConfig().isStaticLink()) {
    HexagonTLSStub *T = getTarget().createTLSStub(StaticStub);
    RelocToProcess.setSymInfo(T->getSymInfo());
    return;
  }
  HexagonTLSStub *T = getTarget().createTLSStub(DynStub);
  rsym = T->getSymInfo();
  RelocToProcess.setSymInfo(rsym);
  CreatePLT(Obj, rsym);
}

//===--------------------------------------------------------------------===//
// HexagonRelocator
//===--------------------------------------------------------------------===//
HexagonRelocator::HexagonRelocator(HexagonLDBackend &TargetReloc,
                                   LinkerConfig &Config, Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(TargetReloc) {
  // Mark force verify bit for specified relcoations
  if (getModule().getPrinter()->verifyReloc() &&
      getConfig().getOptions().getVerifyRelocList().size()) {
    auto &list = getConfig().getOptions().getVerifyRelocList();
    for (auto &i : RelocDesc) {
      if (list.find(getName(i.Type)) != list.end())
        i.ForceVerify = true;
    }
  }
}

Relocator::Result
HexagonRelocator::applyRelocation(Relocation &RelocationToProcess) {
  Relocation::Type type = RelocationToProcess.getType();

  ResolveInfo *SymInfo = RelocationToProcess.getSymInfo();

  if (type > HEXAGON_MAXRELOCS)
    return Relocator::Unknown;

  if (SymInfo) {
    LDSymbol *OutSymbol = SymInfo->getOutputSymbol();
    if (OutSymbol && OutSymbol->hasFragRef()) {
      ELFSection *S =
          OutSymbol->getFragRef()->getFragment()->getOwningSection();
      if (S->isDiscard() ||
          (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> RelocGuard(RelocationMutex);
        issueUndefRef(RelocationToProcess, *S->getInputFile(), S);
        return Relocator::OK;
      }
    }
  }

  // apply the relocation
  return RelocDesc[type].Func(RelocationToProcess, *this, RelocDesc[type]);
}

const char *HexagonRelocator::getName(Relocation::Type RelocationType) const {
  LLVMHexagonRelocInfo Info;
  return LLVMHexagonGetRelocationInfo(RelocationType, &Info) ? Info.Name : "";
}

Relocator::Size
HexagonRelocator::getSize(Relocation::Type RelocationType) const {
  return 32;
}

// Check if relocation type is legal in code-independent links.
bool HexagonRelocator::isPICRelocTypeSupported(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_HEX_LO16:
  case llvm::ELF::R_HEX_HI16:
  case llvm::ELF::R_HEX_16:
  case llvm::ELF::R_HEX_8:
  case llvm::ELF::R_HEX_GPREL16_0:
  case llvm::ELF::R_HEX_GPREL16_1:
  case llvm::ELF::R_HEX_GPREL16_2:
  case llvm::ELF::R_HEX_GPREL16_3:
  case llvm::ELF::R_HEX_HL16:
  case llvm::ELF::R_HEX_32_6_X:
  case llvm::ELF::R_HEX_16_X:
  case llvm::ELF::R_HEX_12_X:
  case llvm::ELF::R_HEX_11_X:
  case llvm::ELF::R_HEX_10_X:
  case llvm::ELF::R_HEX_9_X:
  case llvm::ELF::R_HEX_8_X:
  case llvm::ELF::R_HEX_7_X:
  case llvm::ELF::R_HEX_6_X:
  case llvm::ELF::R_HEX_23_REG:
  case llvm::ELF::R_HEX_IE_LO16:
  case llvm::ELF::R_HEX_IE_HI16:
  case llvm::ELF::R_HEX_IE_32:
  case llvm::ELF::R_HEX_IE_32_6_X:
  case llvm::ELF::R_HEX_IE_16_X:
    return false;
  case llvm::ELF::R_HEX_TPREL_LO16:
  case llvm::ELF::R_HEX_TPREL_HI16:
  case llvm::ELF::R_HEX_TPREL_32:
  case llvm::ELF::R_HEX_TPREL_32_6_X:
  case llvm::ELF::R_HEX_TPREL_16_X:
  case llvm::ELF::R_HEX_TPREL_11_X:
  case llvm::ELF::R_HEX_TPREL_16:
    return getConfig().getOptions().isPIE();
  default:
    return true;
  }
}

bool HexagonRelocator::isRelocSupported(const Relocation &Reloc) const {
  return Reloc.getType() < HEXAGON_MAXRELOCS;
}

bool HexagonRelocator::needsSerialScan(const Relocation &Reloc,
                                       const ELFSection &) const {
  ResolveInfo *Sym = Reloc.getSymInfo();
  const Relocation::Type Type = Reloc.getType();
  const RelocationScanKind Kind = getRelocationScanKind(Type);

  if (Sym->isLocal()) {
    if (Kind == RelocationScanKind::GOT &&
        (Type == llvm::ELF::R_HEX_GOT_32_6_X ||
         Type == llvm::ELF::R_HEX_GOT_11_X))
      return true;
    if (Sym->getVisibility() == ResolveInfo::Hidden)
      return false;
    switch (Kind) {
    case RelocationScanKind::Absolute:
      return Type == llvm::ELF::R_HEX_32 && getConfig().isSharedLibraryOrPIE();
    case RelocationScanKind::GOTRelative:
    case RelocationScanKind::TLSGD:
    case RelocationScanKind::TLSLD:
    case RelocationScanKind::TLSGDPLT:
    case RelocationScanKind::TLSLDPLT:
    case RelocationScanKind::IE:
      return true;
    default:
      return false;
    }
  }

  switch (Kind) {
  case RelocationScanKind::Absolute:
    return getConfig().isSharedLibraryOrPIE() ||
           getTarget().isSymbolPreemptible(*Sym);
  case RelocationScanKind::GOTRelative:
  case RelocationScanKind::GOT:
  case RelocationScanKind::TLSGD:
  case RelocationScanKind::TLSLD:
  case RelocationScanKind::TLSGDPLT:
  case RelocationScanKind::TLSLDPLT:
  case RelocationScanKind::IE:
    return true;
  case RelocationScanKind::Branch:
  case RelocationScanKind::PCRelative:
    if (!getConfig().isStaticLink())
      return getTarget().isSymbolPreemptible(*Sym);
    return !getConfig().getOptions().getDisableGuardForWeakUndefs() &&
           Sym->isWeak() && Sym->isUndef();
  case RelocationScanKind::None:
    return false;
  }
}

HexagonRelocator::RelocationScanKind
HexagonRelocator::getRelocationScanKind(Relocation::Type Type) const {
  switch (Type) {
  case llvm::ELF::R_HEX_LO16:
  case llvm::ELF::R_HEX_HI16:
  case llvm::ELF::R_HEX_16:
  case llvm::ELF::R_HEX_8:
  case llvm::ELF::R_HEX_32_6_X:
  case llvm::ELF::R_HEX_16_X:
  case llvm::ELF::R_HEX_12_X:
  case llvm::ELF::R_HEX_11_X:
  case llvm::ELF::R_HEX_10_X:
  case llvm::ELF::R_HEX_9_X:
  case llvm::ELF::R_HEX_8_X:
  case llvm::ELF::R_HEX_7_X:
  case llvm::ELF::R_HEX_6_X:
  case llvm::ELF::R_HEX_GPREL16_0:
  case llvm::ELF::R_HEX_GPREL16_1:
  case llvm::ELF::R_HEX_GPREL16_2:
  case llvm::ELF::R_HEX_GPREL16_3:
  case llvm::ELF::R_HEX_32:
    return RelocationScanKind::Absolute;
  case llvm::ELF::R_HEX_GOTREL_LO16:
  case llvm::ELF::R_HEX_GOTREL_HI16:
  case llvm::ELF::R_HEX_GOTREL_32:
  case llvm::ELF::R_HEX_GOTREL_32_6_X:
  case llvm::ELF::R_HEX_GOTREL_16_X:
  case llvm::ELF::R_HEX_GOTREL_11_X:
    return RelocationScanKind::GOTRelative;
  case llvm::ELF::R_HEX_GOT_LO16:
  case llvm::ELF::R_HEX_GOT_HI16:
  case llvm::ELF::R_HEX_GOT_32:
  case llvm::ELF::R_HEX_GOT_16:
  case llvm::ELF::R_HEX_GOT_32_6_X:
  case llvm::ELF::R_HEX_GOT_16_X:
  case llvm::ELF::R_HEX_GOT_11_X:
    return RelocationScanKind::GOT;
  case llvm::ELF::R_HEX_GD_GOT_LO16:
  case llvm::ELF::R_HEX_GD_GOT_HI16:
  case llvm::ELF::R_HEX_GD_GOT_32:
  case llvm::ELF::R_HEX_GD_GOT_16:
  case llvm::ELF::R_HEX_GD_GOT_32_6_X:
  case llvm::ELF::R_HEX_GD_GOT_16_X:
  case llvm::ELF::R_HEX_GD_GOT_11_X:
    return RelocationScanKind::TLSGD;
  case llvm::ELF::R_HEX_LD_GOT_LO16:
  case llvm::ELF::R_HEX_LD_GOT_HI16:
  case llvm::ELF::R_HEX_LD_GOT_32:
  case llvm::ELF::R_HEX_LD_GOT_16:
  case llvm::ELF::R_HEX_LD_GOT_32_6_X:
  case llvm::ELF::R_HEX_LD_GOT_16_X:
  case llvm::ELF::R_HEX_LD_GOT_11_X:
    return RelocationScanKind::TLSLD;
  case llvm::ELF::R_HEX_GD_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_GD_PLT_B22_PCREL_X:
  case llvm::ELF::R_HEX_GD_PLT_B32_PCREL_X:
    return RelocationScanKind::TLSGDPLT;
  case llvm::ELF::R_HEX_LD_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_LD_PLT_B22_PCREL_X:
  case llvm::ELF::R_HEX_LD_PLT_B32_PCREL_X:
    return RelocationScanKind::TLSLDPLT;
  case llvm::ELF::R_HEX_PLT_B22_PCREL:
  case llvm::ELF::R_HEX_B22_PCREL:
  case llvm::ELF::R_HEX_B15_PCREL:
  case llvm::ELF::R_HEX_B13_PCREL:
  case llvm::ELF::R_HEX_B9_PCREL:
  case llvm::ELF::R_HEX_B7_PCREL:
    return RelocationScanKind::Branch;
  case llvm::ELF::R_HEX_B7_PCREL_X:
  case llvm::ELF::R_HEX_B9_PCREL_X:
  case llvm::ELF::R_HEX_B13_PCREL_X:
  case llvm::ELF::R_HEX_B15_PCREL_X:
  case llvm::ELF::R_HEX_B22_PCREL_X:
  case llvm::ELF::R_HEX_B32_PCREL_X:
  case llvm::ELF::R_HEX_32_PCREL:
  case llvm::ELF::R_HEX_6_PCREL_X:
    return RelocationScanKind::PCRelative;
  case llvm::ELF::R_HEX_IE_LO16:
  case llvm::ELF::R_HEX_IE_HI16:
  case llvm::ELF::R_HEX_IE_32:
  case llvm::ELF::R_HEX_IE_32_6_X:
  case llvm::ELF::R_HEX_IE_16_X:
  case llvm::ELF::R_HEX_IE_GOT_LO16:
  case llvm::ELF::R_HEX_IE_GOT_HI16:
  case llvm::ELF::R_HEX_IE_GOT_32:
  case llvm::ELF::R_HEX_IE_GOT_16:
  case llvm::ELF::R_HEX_IE_GOT_32_6_X:
  case llvm::ELF::R_HEX_IE_GOT_16_X:
  case llvm::ELF::R_HEX_IE_GOT_11_X:
    return RelocationScanKind::IE;
  default:
    return RelocationScanKind::None;
  }
}

void HexagonRelocator::scanDeferredRelocation(InputFile &Input,
                                              Relocation &Reloc,
                                              ELFSection &Section,
                                              CopyRelocs &CopyRelocSet) {
  eld::IRBuilder &Linker = *getModule().getIRBuilder();
  if (Reloc.getSymInfo()->isLocal())
    scanLocalReloc(Input, Reloc, Linker, Section);
  else
    scanGlobalReloc(Input, Reloc, Linker, Section, CopyRelocSet);
}

void HexagonRelocator::scanLocalReloc(InputFile &InputFile,
                                      Relocation &RelocToProcess,
                                      eld::IRBuilder &Builder,
                                      ELFSection &RelocSection) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&InputFile);
  // rsym - The relocation target symbol
  ResolveInfo *rsym = RelocToProcess.getSymInfo();

  // Special case when the linker makes a symbol local for example linker
  // defined symbols such as _DYNAMIC
  if (getRelocationScanKind(RelocToProcess.getType()) ==
          RelocationScanKind::GOT &&
      (RelocToProcess.getType() == llvm::ELF::R_HEX_GOT_32_6_X ||
       RelocToProcess.getType() == llvm::ELF::R_HEX_GOT_11_X)) {
    CreateGOTAbsolute(Obj, RelocToProcess);
    return;
  }

  if (rsym && (ResolveInfo::Hidden == rsym->getVisibility()))
    return;

  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Absolute:
    if (RelocToProcess.getType() != llvm::ELF::R_HEX_32)
      return;
    // If building PIC object (shared library or PIC executable),
    // a dynamic relocations with RELATIVE type to this location is needed.
    // Reserve an entry in .rel.dyn
    if (getConfig().isSharedLibraryOrPIE()) {
      if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
        return;
      helper_DynRel_init(Obj, &RelocToProcess, rsym,
                         RelocToProcess.getTargetRef()->getFragment(),
                         RelocToProcess.getTargetRef()->getOffset(),
                         llvm::ELF::R_HEX_RELATIVE, getTarget());
      getTarget().checkAndSetHasTextRel(RelocSection);
    }
    return;
  case RelocationScanKind::TLSGD:
    CreateGOTGD(Obj, RelocToProcess, false);
    return;
  case RelocationScanKind::TLSLD:
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    getTLSModuleID(rsym);
    return;

  case RelocationScanKind::TLSGDPLT:
    CreateTLSPLT(Obj, RelocToProcess, HexagonTLSStub::GDtoIE,
                 HexagonTLSStub::GD);
    return;

  case RelocationScanKind::TLSLDPLT:
    CreateTLSPLT(Obj, RelocToProcess, HexagonTLSStub::LDtoLE,
                 HexagonTLSStub::GD);
    return;

  case RelocationScanKind::GOTRelative: {
    // This assumes that GOT exists, so we should handle the assumption as well.
    getTarget().createGOT(GOT::GOTPLT0, nullptr);
    return;
  }

  case RelocationScanKind::GOT:
    return;
  case RelocationScanKind::IE:
    CreateGOTIE(Obj, RelocToProcess);
    return;
  case RelocationScanKind::None:
  case RelocationScanKind::Branch:
  case RelocationScanKind::PCRelative:
    return;
  }
}

void HexagonRelocator::scanGlobalReloc(InputFile &InputFile,
                                       Relocation &RelocToProcess,
                                       eld::IRBuilder &Builder,
                                       ELFSection &RelocSection,
                                       CopyRelocs &CopyRelocs) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&InputFile);
  // rsym - The relocation target symbol
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  HexagonLDBackend &ld_backend = getTarget();
  bool IsBranchReloc = false;

  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Absolute: {
    bool IsSymbolPreemptible = getTarget().isSymbolPreemptible(*rsym);

    // Absolute relocation type, symbol may needs PLT entry or
    // dynamic relocation entry
    if (IsSymbolPreemptible && (rsym->getType() == ResolveInfo::Function)) {
      // create PLT for this symbol if it does not have.
      CreatePLT(Obj, rsym);
    }

    if (ld_backend.symbolNeedsDynRel(*rsym, (rsym->reserved() & ReservePLT),
                                     true)) {
      if (ld_backend.symbolNeedsCopyReloc(RelocToProcess, *rsym)) {
        // check if the option -z nocopyreloc is given
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << rsym->getNameData() << InputFile.getInput()->decoratedPath()
              << rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        CopyRelocs.insert(rsym);
      } else {
        if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
          return;
        helper_DynRel_init(Obj, &RelocToProcess, rsym,
                           RelocToProcess.getTargetRef()->getFragment(),
                           RelocToProcess.getTargetRef()->getOffset(),
                           IsSymbolPreemptible ? llvm::ELF::R_HEX_32
                                               : llvm::ELF::R_HEX_RELATIVE,
                           getTarget());
        getTarget().checkAndSetHasTextRel(RelocSection);
      }
    }
  }
    return;

  case RelocationScanKind::GOTRelative: {
    // This assumes that GOT exists, so we should handle the assumption as well.
    getTarget().createGOT(GOT::GOTPLT0, nullptr);
    return;
  }

  case RelocationScanKind::GOT:
    CreateGOTAbsolute(Obj, RelocToProcess);
    return;

  case RelocationScanKind::TLSGD:
    CreateGOTGD(Obj, RelocToProcess, true);
    return;

  case RelocationScanKind::TLSLD:
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    getTLSModuleID(rsym);
    return;

  case RelocationScanKind::TLSGDPLT:
    CreateTLSPLT(Obj, RelocToProcess, HexagonTLSStub::GDtoIE,
                 HexagonTLSStub::GD);
    return;

  case RelocationScanKind::TLSLDPLT:
    CreateTLSPLT(Obj, RelocToProcess, HexagonTLSStub::LDtoLE,
                 HexagonTLSStub::GD);
    return;

  case RelocationScanKind::Branch:
    IsBranchReloc = true;
    LLVM_FALLTHROUGH;
  case RelocationScanKind::PCRelative: {
    // By default, the code is assumed to be data. If the user needs an
    // explicit stub, the symbol must be a function.
    if (getRelocationScanKind(RelocToProcess.getType()) ==
            RelocationScanKind::PCRelative &&
        RelocToProcess.getType() != llvm::ELF::R_HEX_32_PCREL &&
        RelocToProcess.getType() != llvm::ELF::R_HEX_6_PCREL_X &&
        rsym->getType() == ResolveInfo::Function)
      IsBranchReloc = true;
    if (getConfig().isStaticLink() && IsBranchReloc &&
        !getConfig().getOptions().getDisableGuardForWeakUndefs() &&
        (rsym->isWeak() && rsym->isUndef())) {
      defineSymbolforGuard(Builder, rsym, getTarget());
      // There is really no need to create a PLT here as the symbols are
      // resolved internally to the linker defined symbol.
      return;
    }
    // Dont allocate PLT entries during static linking
    if (getConfig().isStaticLink() || !ld_backend.isSymbolPreemptible(*rsym))
      return;
    CreatePLT(Obj, rsym);
    return;
  }

  case RelocationScanKind::IE:
    CreateGOTIE(Obj, RelocToProcess);
    return;
  case RelocationScanKind::None:
    break;

  } // end of switch
}

void HexagonRelocator::defineSymbolforGuard(eld::IRBuilder &Builder,
                                            ResolveInfo *Symbol,
                                            HexagonLDBackend &Target) {
  static const uint8_t jmprr31[] = {0x00, 0xc0, 0x9f, 0x52};
  auto SymbolName = "__linker_guard_weak_undef";
  // Create a fragment containing jumpr r31.
  if (!GuardSymbol) {
    LayoutInfo *LayoutInfo = Builder.getModule().getLayoutInfo();
    ELFSection *GuardSection = Target.getGuard();
    Fragment *frag = make<RegionFragment>(
        llvm::StringRef((const char *)jmprr31, sizeof(jmprr31)), GuardSection,
        Fragment::Type::Region, 4);
    GuardSection->addFragmentAndUpdateSize(frag);
    GuardSymbol = Builder.addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
        frag->getOwningSection()->getInputFile(), SymbolName,
        ResolveInfo::Function, ResolveInfo::Define, ResolveInfo::Global, 4, 0,
        make<FragmentRef>(*frag, 0), ResolveInfo::Default,
        true /* isPostLTOPhase */);
    GuardSymbol->setShouldIgnore(false);
    if (getConfig().getOptions().isSymbolTracingRequested() &&
        getConfig().getOptions().traceSymbol(SymbolName))
      getConfig().raise(Diag::target_specific_symbol) << SymbolName;
    if (LayoutInfo)
      LayoutInfo->recordFragment(GuardSection->getInputFile(), GuardSection,
                                 frag);
  }
  getConfig().raise(Diag::resolve_undef_weak_guard)
      << Symbol->getNameData()
      << Symbol->getResolvedOrigin()->getInput()->decoratedPath() << SymbolName;
  Symbol->getOutputSymbol()->setFragmentRef(GuardSymbol->getFragRef());
  return;
}

void HexagonRelocator::partialScanRelocation(Relocation &RelocToProcess,
                                             const ELFSection &RelocSection) {
  RelocToProcess.updateAddend(getModule(), getConfig());

  // if we meet a section symbol
  if (RelocToProcess.getSymInfo()->getType() == ResolveInfo::Section) {
    LDSymbol *input_sym = RelocToProcess.getSymInfo()->getOutputSymbol();

    // 1. update the relocation target offset
    assert(input_sym->hasFragRef());
    // 2. get the output ELFSection which the symbol defined in
    ELFSection *out_sect = input_sym->getFragRef()->getOutputELFSection();

    ResolveInfo *sym_info = getModule().getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    RelocToProcess.setSymInfo(sym_info);
  }
}

HexagonGOT *HexagonRelocator::getTLSModuleID(ResolveInfo *R) {
  static HexagonGOT *G = nullptr;
  if (!G) {
    // Allocate 2 got entries and 1 dynamic reloc for R_HEX_LD_GOT*
    G = getTarget().createGOT(GOT::TLS_LD, nullptr);

    helper_DynRel_init(nullptr, nullptr, nullptr, G, 0x0,
                       llvm::ELF::R_HEX_DTPMOD_32, getTarget());
  }

  getTarget().recordGOT(R, G);
  return G;
}

uint32_t HexagonRelocator::getNumRelocs() const { return HEXAGON_MAXRELOCS; }

namespace {

//=========================================//
// Relocation Verifier
//=========================================//
// A preceding extender instruction stores the upper bits of the branch
// displacement. These relocations put only the lower six bits into the
// branch instruction. LLVMHexagonApplyRelocation keeps those six bits
// internally, so skip checking the full displacement against the branch
// instruction's field width.
static bool isExtendedBranchLowRelocation(uint32_t Type) {
  switch (Type) {
  case llvm::ELF::R_HEX_B22_PCREL_X:
  case llvm::ELF::R_HEX_B15_PCREL_X:
  case llvm::ELF::R_HEX_B13_PCREL_X:
  case llvm::ELF::R_HEX_B9_PCREL_X:
  case llvm::ELF::R_HEX_B7_PCREL_X:
    return true;
  default:
    return false;
  }
}

Relocator::Result ApplyReloc(Relocation &RelocToProcess, uint32_t Result,
                             const RelocationDescription &RelocDescriptor,
                             DiagnosticEngine *DiagEngine,
                             const GeneralOptions &Options,
                             HexagonRelocator &Parent) {
  const uint32_t RelocType = RelocToProcess.getType();
  LLVMHexagonRelocInfo Info;
  if (!LLVMHexagonGetRelocationInfo(RelocType, &Info))
    return Relocator::Unknown;

  if ((Info.VerifyAlignment || RelocDescriptor.ForceVerify) &&
      !LLVMHexagonVerifyAlignment(RelocType, Result))
    DiagEngine->raise(Diag::not_aligned)
        << Info.Name << RelocToProcess.getSymInfo()->getNameData()
        << RelocToProcess.getTargetPath(Options)
        << RelocToProcess.getSourcePath(Options) << Info.Alignment;

  const uint32_t Shifted = Info.IsSigned
                               ? static_cast<int32_t>(Result) >> Info.Shift
                               : Result >> Info.Shift;
  const bool CheckRange =
      Info.VerifyRange && !isExtendedBranchLowRelocation(RelocType);
  if (CheckRange && !LLVMHexagonVerifyRange(RelocType, Shifted)) {
    const unsigned Bits = Info.EffectiveBits + Info.Shift;
    if (Info.IsSigned)
      RelocToProcess.issueSignedOverflow(
          Parent, Parent.getConfig(), static_cast<int32_t>(Result),
          llvm::minIntN(Bits), llvm::maxIntN(Bits));
    else
      RelocToProcess.issueUnsignedOverflow(Parent, Parent.getConfig(), Result,
                                           0, llvm::maxUIntN(Bits));
    return Relocator::Overflow;
  }

  if (!CheckRange && RelocDescriptor.ForceVerify &&
      LLVMHexagonIsTruncated(RelocType, Shifted))
    DiagEngine->raise(Diag::reloc_truncated)
        << Info.Name << RelocToProcess.getSymInfo()->getNameData()
        << RelocToProcess.getTargetPath(Options)
        << RelocToProcess.getSourcePath(Options);

  RelocToProcess.getTarget() =
      LLVMHexagonApplyRelocation(RelocType, RelocToProcess.getTarget(), Result);
  return Relocator::OK;
}

//=========================================//
// Each relocation function implementation //
//=========================================//
// R_HEX_NONE
Relocator::Result none(Relocation &RelocToProcess,
                       HexagonRelocator &TargetReloc,
                       RelocationDescription &RelocDescriptor) {
  return Relocator::OK;
}

Relocator::Result relocAbs(Relocation &RelocToProcess,
                           HexagonRelocator &TargetReloc,
                           RelocationDescription &RelocDescriptor) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  Relocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();

  const GeneralOptions &options = TargetReloc.getConfig().getOptions();
  // For absolute relocations, and If we are building a static executable and if
  // the symbol is a weak undefined symbol, it should still use the undefined
  // symbol value which is 0. For non absolute relocations, the call is set to a
  // symbol defined by the linker which returns back to the caller.
  if (rsym && rsym->isWeakUndef() &&
      TargetReloc.getConfig().isNonPIEExecutable()) {
    S = 0;
    return ApplyReloc(RelocToProcess, S + A, RelocDescriptor, DiagEngine,
                      options, TargetReloc);
  }

  // if the flag of target section is not ALLOC, we perform only static
  // relocation.
  if (!RelocToProcess.getTargetRef()->getOutputELFSection()->isAlloc()) {
    return ApplyReloc(RelocToProcess, S + A, RelocDescriptor, DiagEngine,
                      options, TargetReloc);
  }

  if (rsym && rsym->reserved() & Relocator::ReservePLT)
    S = TargetReloc.getTarget().findEntryInPLT(rsym)->getAddr(DiagEngine);

  return ApplyReloc(RelocToProcess, S + A, RelocDescriptor, DiagEngine, options,
                    TargetReloc);
}

Relocator::Result relocPCREL(Relocation &RelocToProcess,
                             HexagonRelocator &TargetReloc,
                             RelocationDescription &RelocDescriptor) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  uint32_t Result;

  Relocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());

  FragmentRef *target_fragref = RelocToProcess.getTargetRef();
  Fragment *target_frag = target_fragref->getFragment();
  ELFSection *target_sect = target_frag->getOutputELFSection();

  Result = S + A - P;

  // for relocs inside non ALLOC, just apply
  if (!target_sect->isAlloc()) {
    Relocator::Result R =
        ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                   TargetReloc.getConfig().getOptions(), TargetReloc);
    if (R == Relocator::Overflow)
      DiagEngine->raise(Diag::pcrel_reloc_overflow)
          << llvm::utohexstr(S) << llvm::utohexstr(A) << llvm::utohexstr(P)
          << llvm::utohexstr(Result);
    return R;
  }

  if (!rsym->isLocal()) {
    if (rsym->reserved() & Relocator::ReservePLT) {
      S = TargetReloc.getTarget().findEntryInPLT(rsym)->getAddr(
          TargetReloc.getConfig().getDiagEngine());
      Result = S + A - P;
      Relocator::Result R =
          ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                     TargetReloc.getConfig().getOptions(), TargetReloc);
      if (R == Relocator::Overflow)
        DiagEngine->raise(Diag::pcrel_reloc_overflow)
            << llvm::utohexstr(S) << llvm::utohexstr(A) << llvm::utohexstr(P)
            << llvm::utohexstr(Result);
      return R;
    }
  }

  Relocator::Result R =
      ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                 TargetReloc.getConfig().getOptions(), TargetReloc);
  if (R == Relocator::Overflow)
    DiagEngine->raise(Diag::pcrel_reloc_overflow)
        << llvm::utohexstr(S) << llvm::utohexstr(A) << llvm::utohexstr(P)
        << llvm::utohexstr(Result);
  return R;
}

// R_HEX_GPREL16_0 and its class : Unsigned Verify
Relocator::Result relocGPREL(Relocation &RelocToProcess,
                             HexagonRelocator &TargetReloc,
                             RelocationDescription &RelocDescriptor) {
  Relocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord GP = TargetReloc.getTarget().getGP();
  uint32_t Result = (uint32_t)(S + A - GP);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_PLT_B22_PCREL: PLT(S) + A - P
Relocator::Result relocPLTB22PCREL(Relocation &RelocToProcess,
                                   HexagonRelocator &TargetReloc,
                                   RelocationDescription &RelocDescriptor) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  // PLT_S depends on if there is a PLT entry.
  Relocator::Address PLTS;
  if ((RelocToProcess.getSymInfo()->reserved() & Relocator::ReservePLT))
    PLTS = TargetReloc.getTarget()
               .findEntryInPLT(RelocToProcess.getSymInfo())
               ->getAddr(DiagEngine);
  else
    PLTS = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::Address P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());
  uint32_t Result = (PLTS + RelocToProcess.getAddend() - P);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_GOT_LO16 and its class : (G) Signed Truncate
// Exception: R_HEX_GOT_11_X : unsigned truncate
Relocator::Result relocGOT(Relocation &RelocToProcess,
                           HexagonRelocator &TargetReloc,
                           RelocationDescription &RelocDescriptor) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  if (!(RelocToProcess.getSymInfo()->reserved() & Relocator::ReserveGOT)) {
    return Relocator::BadReloc;
  }

  Relocator::Address GOTS =
      TargetReloc.getTarget()
          .findEntryInGOT(RelocToProcess.getSymInfo())
          ->getAddr(TargetReloc.getConfig().getDiagEngine());
  Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();
  uint32_t Result = (int32_t)(GOTS - GOT);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_GOTREL_LO16: and its class of relocs
// (S + A - GOT) : Signed Truncate
Relocator::Result relocGOTREL(Relocation &RelocToProcess,
                              HexagonRelocator &TargetReloc,
                              RelocationDescription &RelocDescriptor) {
  Relocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();

  uint32_t Result = (int32_t)(S + A - GOT);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_TPREL* : Signed truncate
// Exceptions: R_HEX_TPREL_16_X and R_HEX_TPREL_11_X : unsigned truncate
// Base TLS template is negative offset from the thread pointer
// ||||||||||||||||||||||||TP||||||||||||
// ^                         ^
// Static (initial) block    Dynamic loaded blocks
// ========================
// Initial TLS template
Relocator::Result relocTPREL(Relocation &RelocToProcess,
                             HexagonRelocator &TargetReloc,
                             RelocationDescription &RelocDescriptor) {
  Relocator::Address BaseSize = TargetReloc.getTarget().getTLSTemplateSize();
  uint32_t S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();

  uint32_t Result = (S + A - BaseSize);

  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_IE_GOT* : Signed Truncate
// Exception R_HEX_IE_GOT_16 : Signed verify
// R_HEX_IE_GOT_1*_X: Unsigned truncate
Relocator::Result relocIEGOT(Relocation &RelocToProcess,
                             HexagonRelocator &TargetReloc,
                             RelocationDescription &RelocDescriptor) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  if (!(rsym->reserved() & Relocator::ReserveGOT)) {
    return Relocator::BadReloc;
  }

  Relocator::Address GOTS =
      TargetReloc.getTarget().findEntryInGOT(rsym)->getAddr(DiagEngine);
  Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();
  uint32_t Result = (int32_t)(GOTS - GOT);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_IE* : Signed Truncate
// Exception R_HEX_IE_16_X : Unsigned truncate
Relocator::Result relocIE(Relocation &RelocToProcess,
                          HexagonRelocator &TargetReloc,
                          RelocationDescription &RelocDescriptor) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  if (!(rsym->reserved() & Relocator::ReserveGOT)) {
    return Relocator::BadReloc;
  }
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  // set up the got and dynamic relocation entries if not exist
  HexagonGOT *entry = TargetReloc.getTarget().findEntryInGOT(rsym);
  Relocator::Address G =
      entry->getOffset(DiagEngine) + entry->getOutputELFSection()->getAddr();

  uint32_t Result = G;
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_GD_GOT* : Signed Truncate
// Exception R_HEX_GD_GOT_16: Signed Verify
// R_HEX_GD_GOT_??_X Unsigned Truncate
Relocator::Result relocGDLDGOT(Relocation &RelocToProcess,
                               HexagonRelocator &TargetReloc,
                               RelocationDescription &RelocDescriptor) {
  ResolveInfo *rsym = RelocToProcess.getSymInfo();
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  HexagonGOT *entry1 = TargetReloc.getTarget().findEntryInGOT(rsym);
  Relocator::Address GOTS =
      entry1->getOffset(DiagEngine) + entry1->getOutputELFSection()->getAddr();
  Relocator::Address GOT = TargetReloc.getTarget().getGOTSymbolAddr();
  uint32_t Result = (GOTS - GOT);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

// R_HEX_GD_PLT_B22_PCREL
Relocator::Result relocGDLDPLT(Relocation &RelocToProcess,
                               HexagonRelocator &TargetReloc,
                               RelocationDescription &RelocDescriptor) {
  Relocator::DWord A = RelocToProcess.getAddend();
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  Relocator::DWord P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());
  uint32_t Result = 0;

  if (TargetReloc.getConfig().isStaticLink()) {
    HexagonRelocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
    Result = S + A - P;
  } else {
    Relocator::Address L = 0;
    if ((RelocToProcess.getSymInfo()->reserved() & Relocator::ReservePLT))
      L = TargetReloc.getTarget()
              .findEntryInPLT(RelocToProcess.getSymInfo())
              ->getAddr(DiagEngine);
    else
      L = TargetReloc.getSymValue(&RelocToProcess);
    Result = (L + A - P);
  }

  return ApplyReloc(RelocToProcess, Result, RelocDescriptor, DiagEngine,
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

Relocator::Result unsupport(Relocation &RelocToProcess,
                            HexagonRelocator &TargetReloc,
                            RelocationDescription &RelocDescriptor) {
  return HexagonRelocator::Unsupport;
}

// R_HEX_DTPREL* : Signed truncate
// Exceptions: R_HEX_DTPREL_16_X and R_HEX_DTPREL_11_X : unsigned truncate
// TLS local template relative relocation
// S + A - T where S is address (not offset in TLS)
Relocator::Result relocDTPREL(Relocation &RelocToProcess,
                              HexagonRelocator &TargetReloc,
                              RelocationDescription &RelocDescriptor) {
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord S;
  if (TargetReloc.getConfig().isStaticLink()) {
    // since this transformation, this is an address
    // of the stub symbol
    S = TargetReloc.getSymValue(&RelocToProcess) -
        TargetReloc.getTarget().getTLSTemplateSize();
  } else {
    // S is already offset into TLS template. Hence we do not
    // need to subtract T from it.
    S = TargetReloc.getSymValue(&RelocToProcess);
  }
  uint32_t Result = (int32_t)(S + A);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

Relocator::Result relocMsg(Relocation &RelocToProcess,
                           HexagonRelocator &TargetReloc,
                           RelocationDescription &RelocDescriptor) {
  Relocator::Address S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord MB = TargetReloc.getTarget().getMsgBase();

  uint32_t Result = (uint32_t)(S + A - MB);
  return ApplyReloc(RelocToProcess, Result, RelocDescriptor,
                    TargetReloc.getConfig().getDiagEngine(),
                    TargetReloc.getConfig().getOptions(), TargetReloc);
}

} // anonymous namespace

} // namespace eld
