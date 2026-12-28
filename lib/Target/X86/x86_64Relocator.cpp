//===- x86_64Relocator.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
#include "eld/Config/GeneralOptions.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "x86_64PLT.h"
#include "x86_64RelocationFunctions.h"
#include "x86_64RelocationInfo.h"
#include "llvm/ADT/Twine.h"
#include "llvm/ADT/bit.h"
#include "llvm/BinaryFormat/ELF.h"

#include <algorithm>
#include <limits>
using namespace eld;

//===--------------------------------------------------------------------===//
// x86_64Relocator
//===--------------------------------------------------------------------===//
x86_64Relocator::x86_64Relocator(x86_64LDBackend &TargetReloc,
                                 LinkerConfig &Config, Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(TargetReloc) {
  // Mark force verify bit for specified relocations
  if (getModule().getPrinter()->verifyReloc() &&
      getConfig().getOptions().getVerifyRelocList().size()) {
    auto &list = getConfig().getOptions().getVerifyRelocList();
    for (auto &i : x86_64::Relocs)
      if (list.find(i.Name) != list.end())
        i.ForceVerify = true;
  }
}

Relocator::Result
x86_64Relocator::applyRelocation(Relocation &RelocationToProcess) {
  Relocation::Type type = RelocationToProcess.getType();

  ResolveInfo *SymInfo = RelocationToProcess.getSymInfo();

  if (type >= x86_64::RelocationTableSize)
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
  return x86_64::Relocs[type].Handler(RelocationToProcess, *this);
}

const char *x86_64Relocator::getName(Relocation::Type RelocType) const {
  if (RelocType >= x86_64::RelocationTableSize)
    return "INVALID_RELOC";
  const char *Name = x86_64::Relocs[RelocType].Name;
  return *Name ? Name : "INVALID_RELOC";
}

Relocator::Size x86_64Relocator::getSize(Relocation::Type RelocType) const {
  if (RelocType >= x86_64::RelocationTableSize)
    return 0;
  return x86_64::Relocs[RelocType].Size;
}

bool x86_64Relocator::isRelocSupported(const Relocation &Reloc) const {
  const Relocation::Type Type = Reloc.getType();
  return Type < x86_64::RelocationTableSize &&
         x86_64::Relocs[Type].Handler != &x86_64::unsupported;
}

bool x86_64Relocator::isPICRelocTypeSupported(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_X86_64_TPOFF32:
  case llvm::ELF::R_X86_64_TPOFF64:
    // A DSO's TP-relative offset is assigned by the loader and cannot be baked
    // into a local-exec relocation. PIE is the main executable, so it is valid.
    return getConfig().getOptions().isPIE();
  default:
    return true;
  }
}

bool x86_64Relocator::reportNonPICRelocation(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_X86_64_TPOFF32:
  case llvm::ELF::R_X86_64_TPOFF64:
    getConfig().raise(Diag::error_tls_local_exec_shared_relocation)
        << getName(Reloc.getType()) << Reloc.getSymInfo()->getNameData()
        << Reloc.getSourcePath(getConfig().getOptions());
    return false;
  default:
    return Relocator::reportNonPICRelocation(Reloc);
  }
}

bool x86_64Relocator::needsSerialScan(const Relocation &Reloc,
                                      const ELFSection &) const {
  ResolveInfo *Sym = Reloc.getSymInfo();

  switch (getRelocationScanKind(Reloc.getType())) {
  case RelocationScanKind::Absolute64:
  case RelocationScanKind::AbsoluteNarrow:
    return getConfig().isSharedLibraryOrPIE() ||
           (!Sym->isLocal() && getTarget().isSymbolPreemptible(*Sym));
  case RelocationScanKind::PLT:
    return !Sym->isLocal() && ((Sym->isIFunc() && getConfig().isStaticLink()) ||
                               getTarget().isSymbolPreemptible(*Sym));
  case RelocationScanKind::GOT:
  case RelocationScanKind::GOTPCRELX:
  case RelocationScanKind::GOTTPOFF:
  case RelocationScanKind::TLSGD:
  case RelocationScanKind::TLSLD:
    return true;
  case RelocationScanKind::None:
    return false;
  }
}

x86_64Relocator::RelocationScanKind
x86_64Relocator::getRelocationScanKind(Relocation::Type Type) const {
  switch (Type) {
  case llvm::ELF::R_X86_64_64:
    return RelocationScanKind::Absolute64;
  case llvm::ELF::R_X86_64_32:
  case llvm::ELF::R_X86_64_32S:
  case llvm::ELF::R_X86_64_16:
  case llvm::ELF::R_X86_64_8:
    return RelocationScanKind::AbsoluteNarrow;
  case llvm::ELF::R_X86_64_PLT32:
    return RelocationScanKind::PLT;
  case llvm::ELF::R_X86_64_GOTPCREL:
  case llvm::ELF::R_X86_64_REX_GOTPCRELX:
    return RelocationScanKind::GOT;
  case llvm::ELF::R_X86_64_GOTPCRELX:
    return RelocationScanKind::GOTPCRELX;
  case llvm::ELF::R_X86_64_GOTTPOFF:
    return RelocationScanKind::GOTTPOFF;
  case llvm::ELF::R_X86_64_TLSGD:
    return RelocationScanKind::TLSGD;
  case llvm::ELF::R_X86_64_TLSLD:
    return RelocationScanKind::TLSLD;
  default:
    return RelocationScanKind::None;
  }
}

void x86_64Relocator::scanDeferredRelocation(InputFile &Input,
                                             Relocation &Reloc,
                                             ELFSection &Section,
                                             CopyRelocs &CopyRelocSet) {
  if (Reloc.getSymInfo()->isLocal())
    scanLocalReloc(Input, Reloc, *getModule().getIRBuilder(), Section);
  else
    scanGlobalReloc(Input, Reloc, *getModule().getIRBuilder(), Section,
                    CopyRelocSet);
}

namespace {

Relocation *initializeDynamicRelocation(ELFObjectFile *Obj, Relocation *R,
                                        ResolveInfo *Symbol, Fragment *F,
                                        uint32_t Offset,
                                        Relocator::Type RelocType,
                                        x86_64LDBackend &B) {
  Relocation *rela_entry = B.getRelaDyn()->createOneReloc();

  rela_entry->setType(RelocType);
  rela_entry->setTargetRef(make<FragmentRef>(*F, Offset));
  rela_entry->setSymInfo(Symbol);

  if (RelocType == llvm::ELF::R_X86_64_GLOB_DAT) {
    // Preemptible symbol: dynamic loader resolves the value; addend must be 0.
    rela_entry->setAddend(0);
  } else if (RelocType == llvm::ELF::R_X86_64_RELATIVE) {
    if (R->getType() == llvm::ELF::R_X86_64_64) {
      // Non-preemptible R_X86_64_64 → preserve original addend
      // Writer will compute final: S + A (see emitRela RELATIVE case)
      rela_entry->setAddend(R->getAddend());
    } else if (R->getType() == llvm::ELF::R_X86_64_GOTPCREL ||
               R->getType() == llvm::ELF::R_X86_64_GOTPCRELX ||
               R->getType() == llvm::ELF::R_X86_64_REX_GOTPCRELX) {
      // Non-preemptible GOT → addend = 0
      // Writer will compute final: S (see emitRela RELATIVE case)
      rela_entry->setAddend(0);
    }
  } else if (RelocType == llvm::ELF::R_X86_64_TPOFF64 ||
             RelocType == llvm::ELF::R_X86_64_DTPMOD64 ||
             RelocType == llvm::ELF::R_X86_64_DTPOFF64) {
    rela_entry->setAddend(0);
  } else if (R) {
    rela_entry->setAddend(R->getAddend());
  } else {
    rela_entry->setAddend(0);
  }

  if (R && (RelocType == llvm::ELF::R_X86_64_RELATIVE ||
            RelocType == llvm::ELF::R_X86_64_IRELATIVE)) {
    B.recordRelativeReloc(rela_entry, R);
  }
  return rela_entry;
}

// Create a GOT entry and attach appropriate dynamic relocation when needed.
// - Non-dynamic case (!hasDynamicReloc): set link-time content to the symbol
// value.
// - PIC/PIE: use RELATIVE for non-preemptible, GLOB_DAT for preemptible.
x86_64GOT &createGOTEntry(ELFObjectFile *Obj, Relocation &RelocToProcess,
                          bool HasDynamicReloc, x86_64LDBackend &B) {
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();
  x86_64GOT *G = B.createGOT(GOT::Regular, Rsym);
  if (!HasDynamicReloc) {
    // Write link-time content into GOT for static/non-dynamic case.
    G->setValueType(GOT::SymbolValue);
    return *G;
  }
  // A non-default-visibility weak undefined symbol resolves to 0; no dynamic
  // relocation needed.
  if ((Rsym->isHidden() || Rsym->isProtected()) && Rsym->isWeakUndef())
    return *G;

  bool UseRelative = !B.isSymbolPreemptible(*Rsym);
  initializeDynamicRelocation(Obj, &RelocToProcess, Rsym, G, 0x0,
                              UseRelative ? llvm::ELF::R_X86_64_RELATIVE
                                          : llvm::ELF::R_X86_64_GLOB_DAT,
                              B);
  return *G;
}

} // namespace

x86_64GOT *x86_64Relocator::getTLSModuleID(ResolveInfo *R, bool IsStatic) {
  static x86_64GOT *G = nullptr;
  if (G != nullptr) {
    getTarget().recordGOT(R, G);
    return G;
  }

  G = getTarget().createGOT(GOT::TLS_LD, nullptr);

  ASSERT(!IsStatic,
         "We always need to relax if -static because libc.a doesn't "
         "contain__tls_get_addr(). Relaxations are currently unsupported");

  if (!IsStatic)
    initializeDynamicRelocation(nullptr, nullptr, nullptr, G, 0x0,
                                llvm::ELF::R_X86_64_DTPMOD64, getTarget());

  getTarget().recordGOT(R, G);
  return G;
}
void x86_64Relocator::scanLocalReloc(InputFile &LinkInput,
                                     Relocation &RelocToProcess,
                                     eld::IRBuilder &Builder,
                                     ELFSection &RelocSection) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();
  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Absolute64: {
    if (getConfig().isSharedLibraryOrPIE()) {
      if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
        return;
      Rsym->setReserved(Rsym->reserved() | ReserveRel);
      getTarget().checkAndSetHasTextRel(RelocSection);
      initializeDynamicRelocation(Obj, &RelocToProcess, Rsym,
                                  RelocToProcess.getTargetRef()->getFragment(),
                                  RelocToProcess.getTargetRef()->getOffset(),
                                  llvm::ELF::R_X86_64_RELATIVE, getTarget());
    }
    return;
  }
  case RelocationScanKind::AbsoluteNarrow:
    if (getConfig().isSharedLibraryOrPIE())
      checkDynamicRelocAllowed(RelocToProcess, RelocSection, true);
    return;
  case RelocationScanKind::GOTTPOFF: {
    if (Rsym->reserved() & ReserveGOT)
      return;
    x86_64GOT *G = getTarget().createGOT(GOT::TLS_IE, Rsym);
    // For executables, the symbol's offset from the thread pointer is fixed at
    // link time. For shared objects, the dynamic loader must compute the offset
    // at load time, so emit R_X86_64_TPOFF64.
    if (getConfig().isBuildingExecutable()) {
      G->setValueType(GOT::TLSStaticSymbolValue);
    } else {
      initializeDynamicRelocation(Obj, &RelocToProcess, Rsym, G, 0x0,
                                  llvm::ELF::R_X86_64_TPOFF64, getTarget());
      getTarget().setHasStaticTLS();
    }
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::GOTPCRELX: {
    // Relaxability is decided per relocation (it inspects this reference's own
    // opcode bytes), so it must be checked before the per-symbol ReserveGOT
    // short-circuit: a non-relaxable reference to the same symbol may have
    // reserved a GOT slot first. With --relax, local symbols are always
    // non-preemptible; skip the GOT slot for the relaxable reference and record
    // it so postProcessing can patch it without re-walking.
    if (getConfig().getOptions().getRelax() &&
        getTarget().isGOTPCRELXRelaxable(&RelocToProcess)) {
      getTarget().recordGOTPCRELXRelaxCandidate(&RelocToProcess);
      return;
    }
    if (Rsym->reserved() & ReserveGOT)
      return;
    createGOTEntry(Obj, RelocToProcess, !getConfig().isStaticLink(),
                   getTarget());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::GOT: {
    if (Rsym->reserved() & ReserveGOT)
      return;
    createGOTEntry(Obj, RelocToProcess, !getConfig().isStaticLink(),
                   getTarget());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::TLSLD: {
    getTLSModuleID(RelocToProcess.getSymInfo(), getConfig().isStaticLink());
    return;
  }
  case RelocationScanKind::None:
  case RelocationScanKind::PLT:
  case RelocationScanKind::TLSGD:
    break;
  }
}

void x86_64Relocator::scanGlobalReloc(InputFile &LinkInput,
                                      Relocation &RelocToProcess,
                                      eld::IRBuilder &Builder,
                                      ELFSection &RelocSection,
                                      CopyRelocs &CopyRelocs) {

  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();

  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Absolute64: {
    bool IsSymbolPreemptible = getTarget().isSymbolPreemptible(*Rsym);
    if (getTarget().symbolNeedsDynRel(*Rsym, (Rsym->reserved() & ReservePLT),
                                      true)) {
      // COPY relocations for data symbols referenced from non-PIC
      // executables
      if (getTarget().symbolNeedsCopyReloc(RelocToProcess, *Rsym)) {
        if (getConfig().getOptions().hasNoCopyReloc()) {
          // Honor -z nocopyreloc
          getConfig().raise(Diag::copyrelocs_is_error)
              << Rsym->getNameData() << LinkInput.getInput()->decoratedPath()
              << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        // Copy relocations are created after the whole scan completes.
        CopyRelocs.insert(Rsym);
        return;
      }
      // No copy reloc needed: emit a dynamic relocation as before
      if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
        return;
      Rsym->setReserved(Rsym->reserved() | ReserveRel);
      getTarget().checkAndSetHasTextRel(RelocSection);
      initializeDynamicRelocation(Obj, &RelocToProcess, Rsym,
                                  RelocToProcess.getTargetRef()->getFragment(),
                                  RelocToProcess.getTargetRef()->getOffset(),
                                  IsSymbolPreemptible
                                      ? llvm::ELF::R_X86_64_64
                                      : llvm::ELF::R_X86_64_RELATIVE,
                                  getTarget());
    }
    return;
  }

  case RelocationScanKind::AbsoluteNarrow: {
    const bool IsAbsReloc = true;
    if (getTarget().symbolNeedsDynRel(*Rsym, (Rsym->reserved() & ReservePLT),
                                      IsAbsReloc)) {
      // For truncated absolute relocations, we cannot emit a suitable dynamic
      // reloc; require a COPY relocation for data symbols.
      if (getTarget().symbolNeedsCopyReloc(RelocToProcess, *Rsym)) {
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << Rsym->getNameData() << LinkInput.getInput()->decoratedPath()
              << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        CopyRelocs.insert(Rsym);
        return;
      }
      getConfig().raise(Diag::non_pic_relocation)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData()
          << RelocToProcess.getSourcePath(getConfig().getOptions());
      getTarget().getModule().setFailure(true);
    }
    return;
  }

  case RelocationScanKind::PLT: {
    // return if we already create plt for this symbol
    if (Rsym->reserved() & ReservePLT)
      return;

    // create IRELATIVE for IFUNC symbol
    if (Rsym->getType() == ResolveInfo::IndirectFunc &&
        getConfig().isStaticLink()) {
      getTarget().createPLT(Rsym, true);
      Rsym->setReserved(Rsym->reserved() | ReservePLT);
      return;
    }
    // if symbol is defined in the output file and it's not
    // preemptible, no need plt
    if (!getTarget().isSymbolPreemptible(*Rsym)) {
      return;
    }

    // Symbol needs PLT entry, we need to reserve a PLT entry
    // and the corresponding GOT and dynamic relocation entry
    // in .got and .rel.plt.
    getTarget().createPLT(Rsym);
    Rsym->setReserved(Rsym->reserved() | ReservePLT);
    return;
  }
  case RelocationScanKind::GOTPCRELX: {
    // Relaxability is decided per relocation (it inspects this reference's own
    // opcode bytes), so it must be checked before the per-symbol ReserveGOT
    // short-circuit: a non-relaxable reference to the same symbol may have
    // reserved a GOT slot first. With --relax, non-preemptible non-IFUNC
    // symbols with a relaxable opcode are handled by postProcessing: no GOT
    // slot is needed and an out-of-range displacement is a link error. An
    // addend != -4 or an unknown opcode keeps the GOT slot.
    if (getConfig().getOptions().getRelax() &&
        getTarget().isGOTPCRELXRelaxable(&RelocToProcess)) {
      getTarget().recordGOTPCRELXRelaxCandidate(&RelocToProcess);
      return;
    }
    if (Rsym->reserved() & ReserveGOT)
      return;
    createGOTEntry(Obj, RelocToProcess, !getConfig().isStaticLink(),
                   getTarget());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::GOT: {
    if (Rsym->reserved() & ReserveGOT)
      return;
    createGOTEntry(Obj, RelocToProcess, !getConfig().isStaticLink(),
                   getTarget());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::GOTTPOFF: {
    if (Rsym->reserved() & ReserveGOT)
      return;
    x86_64GOT *G = getTarget().createGOT(GOT::TLS_IE, Rsym);
    const bool IsExec = getConfig().isBuildingExecutable();
    const bool preemptible = getTarget().isSymbolPreemptible(*Rsym);
    if (IsExec && !preemptible) {
      G->setValueType(GOT::TLSStaticSymbolValue);
    } else {
      initializeDynamicRelocation(Obj, &RelocToProcess, Rsym, G, 0x0,
                                  llvm::ELF::R_X86_64_TPOFF64, getTarget());
      getTarget().setHasStaticTLS();
    }
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::TLSGD: {
    if (Rsym->reserved() & ReserveGOT)
      return;

    // Create GD GOT pair (x86_64GDGOT creates both entries)
    x86_64GOT *G = getTarget().createGOT(GOT::TLS_GD, Rsym);

    // The module ID is known only at load time. A non-preemptible symbol is
    // bound in this output, so its module is the one containing this GOT
    // entry: the DTPMOD64 names no symbol, so the loader does no lookup and
    // uses this module itself. A preemptible symbol keeps its name, so the
    // loader looks it up and a definition in another module can preempt it.
    const bool IsPreemptible = getTarget().isSymbolPreemptible(*Rsym);
    initializeDynamicRelocation(Obj, &RelocToProcess,
                                IsPreemptible ? Rsym : nullptr, G->getFirst(),
                                0x0, llvm::ELF::R_X86_64_DTPMOD64, getTarget());

    if (IsPreemptible) {
      // Preemptible: emit DTPOFF64 (dynamic loader fills it)
      initializeDynamicRelocation(Obj, &RelocToProcess, Rsym, G->getNext(), 0x0,
                                  llvm::ELF::R_X86_64_DTPOFF64, getTarget());
    } else {
      // Non-preemptible: fill second entry at link time
      G->getNext()->setValueType(GOT::TLSStaticSymbolValue);
    }

    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::TLSLD: {
    getTLSModuleID(RelocToProcess.getSymInfo(), getConfig().isStaticLink());
    return;
  }
  case RelocationScanKind::None:
    break;

  } // end of switch
}

void x86_64Relocator::defineSymbolforGuard(eld::IRBuilder &Builder,
                                           ResolveInfo *Symbol,
                                           x86_64LDBackend &Target) {
  return;
}

void x86_64Relocator::partialScanRelocation(Relocation &RelocToProcess,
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

uint32_t x86_64Relocator::getNumRelocs() const {
  return x86_64::RelocationTableSize;
}

//=========================================//
// Relocation Verifier
//=========================================//
template <typename T>
Relocator::Result VerifyRelocAsNeededHelper(Relocation &RelocToProcess,
                                            T Result,
                                            DiagnosticEngine *DiagEngine,
                                            const GeneralOptions &Options,
                                            x86_64Relocator &Parent) {
  const x86_64::RelocationDescriptor &Desc =
      x86_64::Relocs[RelocToProcess.getType()];
  Relocator::Result R = Relocator::OK;

  if (Desc.VerifyRange && !x86_64::verifyRangeX86_64(Desc, Result)) {
    if (Desc.IsSigned)
      return checkSignedRange(RelocToProcess, Parent,
                              llvm::bit_cast<int64_t>(Result), Desc.Size);
    return reportUnsignedOverflow(RelocToProcess, Parent, Result, Desc.Size);
  }

  if (Desc.ForceVerify && x86_64::isTruncatedX86_64(Desc, Result)) {
    DiagEngine->raise(Diag::reloc_truncated)
        << Desc.Name << RelocToProcess.getSymInfo()->getNameData()
        << RelocToProcess.getTargetPath(Options)
        << RelocToProcess.getSourcePath(Options);
  }
  return R;
}

void x86_64Relocator::computeTLSOffsets() {
  std::vector<ELFSegment *> TlsSegments =
      getTarget().getELFSegmentTable().getSegments(llvm::ELF::PT_TLS);
  if (TlsSegments.empty())
    return;

  // The x86-64 TPOFF value is relative to the thread pointer.  With TLS
  // Variant 2, the thread pointer is placed after the complete TLS image,
  // rounded up to the required alignment.  A linker script may produce more
  // than one PT_TLS segment, so use the complete span rather than one
  // segment's memsz.  Empty PT_TLS segments do not contribute to the image.
  bool HasNonEmptySegment = false;
  uint64_t ImageStart = std::numeric_limits<uint64_t>::max();
  uint64_t ImageEnd = 0;
  uint64_t ImageAlignment = 1;
  for (ELFSegment *Segment : TlsSegments) {
    if (Segment->getMemsz() == 0)
      continue;

    const uint64_t SegmentEnd = Segment->getVaddr() + Segment->getMemsz();
    ImageStart = std::min(ImageStart, Segment->getVaddr());
    ImageEnd = std::max(ImageEnd, SegmentEnd);
    ImageAlignment = std::max(ImageAlignment, Segment->getAlign());
    HasNonEmptySegment = true;
  }

  if (!HasNonEmptySegment)
    return;

  const uint64_t AlignedEnd = llvm::alignTo(ImageEnd, ImageAlignment);
  const uint64_t ThreadPointerOffset = AlignedEnd - ImageStart;
  GNULDBackend::setTLSTemplateSize(ThreadPointerOffset);
}

template <typename T>
Relocator::Result
ApplyReloc(Relocation &RelocToProcess, T Result, DiagnosticEngine *DiagEngine,
           const GeneralOptions &Options, x86_64Relocator &Parent) {
  // Verify the Relocation.
  Relocator::Result R = Relocator::OK;
  R = VerifyRelocAsNeededHelper(RelocToProcess, Result, DiagEngine, Options,
                                Parent);
  if (R != Relocator::OK)
    return R;

  // Apply the relocation
  const x86_64::RelocationDescriptor &Desc =
      x86_64::Relocs[RelocToProcess.getType()];
  RelocToProcess.getTarget() =
      x86_64::doRelocX86_64(Desc, RelocToProcess.getTarget(), Result);
  return R;
}

//=========================================//
// Each relocation function implementation //
//=========================================//
// R_X86_64_NONE
Relocator::Result x86_64::none(Relocation &RelocToProcess,
                               x86_64Relocator &TargetReloc) {
  return Relocator::OK;
}

Relocator::Result applyRel(Relocation &RelocToProcess, Relocator::DWord Result,
                           DiagnosticEngine *DiagEngine,
                           const GeneralOptions &Options,
                           x86_64Relocator &Parent) {
  return ApplyReloc(RelocToProcess, Result, DiagEngine, Options, Parent);
}

Relocator::Result x86_64::relocAbs(Relocation &RelocToProcess,
                                   x86_64Relocator &TargetReloc) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();
  Relocator::Address S =
      RelocToProcess.symValue(TargetReloc.getModule(), TargetReloc.getConfig());
  Relocator::DWord A = RelocToProcess.getAddend();
  const GeneralOptions &options = TargetReloc.getConfig().getOptions();
  // For absolute relocations, and If we are building a static executable and if
  // the symbol is a weak undefined symbol, it should still use the undefined
  // symbol value which is 0. For non absolute relocations, the call is set to a
  // symbol defined by the linker which returns back to the caller.

  if (Rsym && Rsym->isWeakUndef() &&
      TargetReloc.getConfig().isNonPIEExecutable()) {
    S = 0;
    return ApplyReloc(RelocToProcess, S + A, DiagEngine, options, TargetReloc);
  }

  // if the flag of target section is not ALLOC, we eprform only static
  // relocation.
  if (!RelocToProcess.getTargetRef()->getOutputELFSection()->isAlloc()) {
    return ApplyReloc(RelocToProcess, S + A, DiagEngine, options, TargetReloc);
  }

  if (Rsym && (Rsym->reserved() & Relocator::ReserveRel)) {
    return Relocator::OK; // Skip writing
  }
  // FIXME PLT STUFF
  //  if (rsym && rsym->reserved() & Relocator::ReservePLT)
  //    S =
  //    pParent.getTarget().findEntryInPLT(rsym)->getAddr(config().getDiagEngine());

  return ApplyReloc(RelocToProcess, S + A, DiagEngine, options, TargetReloc);
}

Relocator::Result x86_64::relocPCRel(Relocation &RelocToProcess,
                                     x86_64Relocator &TargetReloc) {
  //  ResolveInfo *rsym = pReloc.symInfo();
  Relocator::DWord Result;
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  Relocator::Address S =
      RelocToProcess.symValue(TargetReloc.getModule(), TargetReloc.getConfig());
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());

  FragmentRef *target_fragref = RelocToProcess.getTargetRef();
  Fragment *target_frag = target_fragref->getFragment();
  ELFSection *target_sect = target_frag->getOutputELFSection();

  Result = S + A - P;
  const GeneralOptions &options = TargetReloc.getConfig().getOptions();
  // for relocs inside non ALLOC, just apply
  if (!target_sect->isAlloc()) {
    return applyRel(RelocToProcess, Result, DiagEngine, options, TargetReloc);
  }

  // FIXME PLT STUFF
  //  if (!rsym->isLocal()) {
  //    if (rsym->reserved() & Relocator::ReservePLT) {
  //      S =
  //      pParent.getTarget().findEntryInPLT(rsym)->getAddr(config().getDiagEngine());
  //      Result = S + A - P;
  //      applyRel(pReloc, Result, DiagEngine, options, pParent);
  //      return Relocator::OK;
  //    }
  //  }

  return applyRel(RelocToProcess, Result, DiagEngine, options, TargetReloc);
}

// R_X86_64_PLT32 - PC-relative 32-bit relocation for function calls
// Formula: S + A - P (or PLT_entry + A - P if symbol has PLT)
Relocator::Result x86_64::relocPLT32(Relocation &RelocToProcess,
                                     x86_64Relocator &TargetReloc) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *SymInfo = RelocToProcess.getSymInfo();
  Relocator::Address S;
  if (SymInfo->reserved() & Relocator::ReservePLT) {
    // Symbol has PLT entry - redirect through PLT
    x86_64PLT *PltEntry = TargetReloc.getTarget().findEntryInPLT(SymInfo);
    S = PltEntry->getAddr(DiagEngine);
  } else {
    // No PLT entry - use direct symbol address
    S = RelocToProcess.symValue(TargetReloc.getModule(),
                                TargetReloc.getConfig());
  }
  // Calculate PC-relative offset: S + A - P
  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());
  Relocator::DWord Result = S + A - P;
  return applyRel(RelocToProcess, Result, DiagEngine,
                  TargetReloc.getConfig().getOptions(), TargetReloc);
}

Relocator::Result x86_64::unsupported(Relocation &RelocToProcess,
                                      x86_64Relocator &TargetReloc) {
  return x86_64Relocator::Unsupport;
}

/// Apply GOT-relative relocations: GOT[S] + A - P
///
/// Unified handler for GOTPCREL, GOTPCRELX, REX_GOTPCRELX,
// and TLS related relocations GOTTPOFF and TLSGD.
/// These relocations share the same application formula but differ in GOT
/// entry type (regular vs TLS) determined during relocation scanning.
Relocator::Result x86_64::relocGOTRelative(Relocation &RelocToProcess,
                                           x86_64Relocator &TargetReloc) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  ResolveInfo *SymInfo = RelocToProcess.getSymInfo();
  const GeneralOptions &options = TargetReloc.getConfig().getOptions();

  // For relaxable GOTPCRELX relocations, postProcessing handles the opcode
  // patch and displacement. Skip apply here to avoid a null GOT entry lookup.
  if (TargetReloc.getTarget().isGOTPCRELXRelaxCandidate(&RelocToProcess))
    return Relocator::OK;

  Relocator::DWord A = RelocToProcess.getAddend();
  Relocator::DWord P =
      RelocToProcess.place(TargetReloc.getModule(), TargetReloc.getConfig());
  x86_64GOT *GotEntry = TargetReloc.getTarget().findEntryInGOT(SymInfo);
  uint64_t Result = GotEntry->getAddr(DiagEngine) + A - P;
  return applyRel(RelocToProcess, Result, DiagEngine, options, TargetReloc);
}

Relocator::Result x86_64::relocTPOFF(Relocation &RelocToProcess,
                                     x86_64Relocator &TargetReloc) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  const GeneralOptions &options = TargetReloc.getConfig().getOptions();

  uint64_t TLSTemplateSize = TargetReloc.getTarget().getTLSTemplateSize();

  if (TLSTemplateSize == 0) {
    TargetReloc.getConfig().raise(Diag::no_pt_tls_segment);
    return Relocator::BadReloc;
  }

  uint64_t S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  uint64_t Result = S + A - TLSTemplateSize;

  return ApplyReloc(RelocToProcess, Result, DiagEngine, options, TargetReloc);
}

Relocator::Result x86_64::relocDTPOFF(Relocation &RelocToProcess,
                                      x86_64Relocator &TargetReloc) {
  DiagnosticEngine *DiagEngine = TargetReloc.getConfig().getDiagEngine();
  const GeneralOptions &options = TargetReloc.getConfig().getOptions();
  uint64_t S = TargetReloc.getSymValue(&RelocToProcess);
  Relocator::DWord A = RelocToProcess.getAddend();
  int64_t Result = S + A;
  return ApplyReloc(RelocToProcess, Result, DiagEngine, options, TargetReloc);
}
