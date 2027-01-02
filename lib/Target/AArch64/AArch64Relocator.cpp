//===- AArch64Relocator.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "AArch64Relocator.h"
#include "AArch64InsnHelpers.h"
#include "AArch64PLT.h"
#include "AArch64RelocationFunctions.h"
#include "AArch64RelocationHelpers.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/ADT/Twine.h"
#include "llvm/ADT/bit.h"
#include "llvm/BinaryFormat/ELF.h"
#include <map>

using namespace eld;

namespace {

static Relocator::Result emitSignedOrUnsignedRangeOverflow(Relocation &Rel,
                                                           AArch64Relocator &R,
                                                           int64_t Value,
                                                           unsigned Bits) {
  int64_t Min = llvm::minIntN(Bits);
  int64_t Max = llvm::maxUIntN(Bits);
  Rel.issueSignedOverflow(R, R.getConfig(), Value, Min, Max);
  return Relocator::Overflow;
}

static bool isAuthReloc(const Relocation &Reloc) {
  Relocation::Type Type = Reloc.getType();
  return Type == llvm::ELF::R_AARCH64_AUTH_ABS64 ||
         Type == llvm::ELF::R_AARCH64_AUTH_RELATIVE;
}

static uint64_t getSigningSchema(const Relocation &Reloc) {
  if (!isAuthReloc(Reloc))
    return 0ULL;
  // PAuth signing schema is encoded in the top 32-bits
  return Reloc.getTarget() & 0xFFFFFFFF00000000ULL;
}

/// helper_DynRel - Get an relocation entry in .rela.dyn
Relocation *helper_DynRel_init(ELFObjectFile *Obj, Relocation *R,
                               ResolveInfo *TargetSymbol, Fragment *F,
                               uint32_t FragmentOffset, Relocator::Type Type,
                               AArch64LDBackend &B) {
  Relocation *RelaEntry = nullptr;

  if (Type == R_AARCH64_TLSDESC)
    RelaEntry = B.getRelaPLT()->createOneReloc();
  else
    RelaEntry = B.getRelaDyn()->createOneReloc();

  RelaEntry->setType(Type);
  RelaEntry->setTargetRef(make<FragmentRef>(*F, FragmentOffset));
  RelaEntry->setSymInfo(TargetSymbol);
  if (R)
    RelaEntry->setAddend(R->getAddend());

  // This is one insane thing, that we need to do. scanRelocations is called
  // rightly before merge sections, so any strings that are merged need to be
  // updated after merge is done to get the right symbol value. Lets record the
  // fact that we created a relative relocation for a relocation that may be
  // pointing to a merge string.
  if (R && (Type == llvm::ELF::R_AARCH64_RELATIVE ||
            Type == llvm::ELF::R_AARCH64_IRELATIVE ||
            Type == llvm::ELF::R_AARCH64_AUTH_RELATIVE)) {
    B.recordRelativeReloc(RelaEntry, R);
  }

  return RelaEntry;
}

AArch64GOT &CreateGOT(ELFObjectFile *Obj, Relocation &Reloc,
                      bool HasDynamicReloc, AArch64LDBackend &B, bool IsExec) {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  AArch64GOT *G = B.createGOT(GOT::Regular, Rsym);

  if (!HasDynamicReloc) {
    G->setValueType(GOT::SymbolValue);
    return *G;
  }

  // A non-default-visibility weak undefined symbol resolves to 0; no dynamic
  // relocation needed.
  if ((Rsym->isHidden() || Rsym->isProtected()) && Rsym->isWeakUndef())
    return *G;

  // If the symbol is not preemptible and we are not building an executable,
  // then try to use a relative reloc. We use a relative reloc if the symbol is
  // hidden otherwise.
  bool UseRelative =
      (Rsym->isHidden() || (!IsExec && !B.isSymbolPreemptible(*Rsym)));
  helper_DynRel_init(Obj, &Reloc, Rsym, G, 0x0,
                     UseRelative ? llvm::ELF::R_AARCH64_RELATIVE
                                 : llvm::ELF::R_AARCH64_GLOB_DAT,
                     B);
  if (UseRelative) {
    G->setValueType(GOT::SymbolValue);
  }
  return *G;
}

} // namespace

//===----------------------------------------------------------------------===//
// Relocation Functions and Tables
//===----------------------------------------------------------------------===//
DECL_AARCH64_APPLY_RELOC_FUNCS

/// the prototype of applying function
typedef Relocator::Result (*ApplyFunctionType)(Relocation &Reloc,
                                               AArch64Relocator &Parent);

// the table entry of applying functions
class ApplyFunctionEntry {
public:
  ApplyFunctionEntry() {}
  ApplyFunctionEntry(ApplyFunctionType Apply, const char *RelocName,
                     size_t EntrySize = 0)
      : Func(Apply), Name(RelocName), Size(EntrySize) {}
  ApplyFunctionType Func;
  const char *Name;
  size_t Size;
};
typedef std::map<Relocator::Type, ApplyFunctionEntry> ApplyFunctionMap;

static const ApplyFunctionMap::value_type ApplyFunctionList[] = {
    DECL_AARCH64_APPLY_RELOC_FUNC_PTRS(ApplyFunctionMap::value_type,
                                       ApplyFunctionEntry)};

// declare the table of applying functions
static ApplyFunctionMap ApplyFunctions(ApplyFunctionList,
                                       ApplyFunctionList +
                                           sizeof(ApplyFunctionList) /
                                               sizeof(ApplyFunctionList[0]));

//===----------------------------------------------------------------------===//
// AArch64Relocator
//===----------------------------------------------------------------------===//
AArch64Relocator::AArch64Relocator(AArch64LDBackend &Parent,
                                   LinkerConfig &Config, Module &Module)
    : Relocator(Config, Module), TargetBackend(Parent) {}

bool AArch64Relocator::isRelocSupported(const Relocation &Reloc) const {
  Relocation::Type Type = Reloc.getType();
  // valid types are 0x0, 0x100-0x244
  if ((Type < 0x100 || Type > 0x244) && (Type != 0x0) &&
      (Type != R_AARCH64_COPY_INSN))
    return false;

  auto Iter = ApplyFunctions.find(Type);

  assert(Iter != ApplyFunctions.end());

  return Iter->second.Func != unsupport;
}

bool AArch64Relocator::isPICRelocTypeSupported(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_AARCH64_ABS16:
    return false;
  case llvm::ELF::R_AARCH64_TLSLE_ADD_TPREL_LO12_NC:
  case llvm::ELF::R_AARCH64_TLSLE_ADD_TPREL_LO12:
  case llvm::ELF::R_AARCH64_TLSLE_ADD_TPREL_HI12:
    return getConfig().getOptions().isPIE();
  default:
    break;
  }
  return true;
}

bool AArch64Relocator::relocNeedsDynRel(Relocation &Reloc) const {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  // Need dynamic relocations to sign pointers at runtime
  if (isAuthReloc(Reloc)) {
    // PAuth spec 8.1.1:
    // "if the target symbol is an undefined weak reference, the result of
    // the relocation is 0 (nullptr) regardless of the signing schema"
    if (Rsym && Rsym->isWeak() && Rsym->isUndef())
      return false;
    return true;
  }
  bool IsAbsReloc = Reloc.getType() == llvm::ELF::R_AARCH64_ABS64 ||
                    Reloc.getType() == llvm::ELF::R_AARCH64_ABS32 ||
                    Reloc.getType() == llvm::ELF::R_AARCH64_ABS16 ||
                    Reloc.getType() == llvm::ELF::R_AARCH64_AUTH_ABS64;
  return getTarget().symbolNeedsDynRel(*Rsym, (Rsym->reserved() & ReservePLT),
                                       IsAbsReloc);
}

Relocator::Result AArch64Relocator::applyRelocation(Relocation &Relocation) {
  if (!isRelocSupported(Relocation))
    return Relocator::Unknown;

  ResolveInfo *SymInfo = Relocation.getSymInfo();

  if (SymInfo) {
    LDSymbol *OutSymbol = SymInfo->getOutputSymbol();
    if (OutSymbol && OutSymbol->hasFragRef()) {
      ELFSection *S =
          OutSymbol->getFragRef()->getFragment()->getOwningSection();
      if (S->isDiscard() ||
          (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> RelocGuard(RelocationMutex);
        issueUndefRef(Relocation, *S->getInputFile(), S);
        return Relocator::OK;
      }
    }
  }

  Relocation::Type Type = Relocation.getType();
  return ApplyFunctions[Type].Func(Relocation, *this);
}

const char *AArch64Relocator::getName(Relocator::Type Type) const {
  assert(ApplyFunctions.find(Type) != ApplyFunctions.end());
  return ApplyFunctions[Type].Name;
}

uint32_t AArch64Relocator::getNumRelocs() const { return AARCH64_MAXRELOCS; }

Relocator::Size AArch64Relocator::getSize(Relocation::Type Type) const {
  if (ApplyFunctions.find(Type) == ApplyFunctions.end())
    return 0;
  return ApplyFunctions[Type].Size;
}

void AArch64Relocator::scanLocalReloc(InputFile &SourceInput, Relocation &Reloc,
                                      const ELFSection &SourceSection) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&SourceInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = Reloc.getSymInfo();
  const Relocation::Type Type = Reloc.getType();
  switch (getRelocationScanKind(Type)) {
  case RelocationScanKind::Absolute: {
    if (Type == llvm::ELF::R_AARCH64_AUTH_ABS64 ||
        Type == llvm::ELF::R_AARCH64_ABS64) {
      bool IsAuthAbs = Type == llvm::ELF::R_AARCH64_AUTH_ABS64;
      // If building PIC object (shared library or PIC executable)
      // or dealing with a signed relocation, a dynamic relocation with
      // RELATIVE type to this location is needed.
      if (getConfig().isSharedLibraryOrPIE() || IsAuthAbs) {
        if (!checkDynamicRelocAllowed(Reloc, SourceSection, true))
          return;
        Rsym->setReserved(Rsym->reserved() | ReserveRel);
        getTarget().checkAndSetHasTextRel(SourceSection);
        Relocation::Type RelType = IsAuthAbs
                                       ? llvm::ELF::R_AARCH64_AUTH_RELATIVE
                                       : llvm::ELF::R_AARCH64_RELATIVE;
        helper_DynRel_init(
            Obj, &Reloc, Rsym, Reloc.getTargetRef()->getFragment(),
            Reloc.getTargetRef()->getOffset(), RelType, TargetBackend);
      }
      return;
    }

    // If building PIC object (shared library or PIC executable), a dynamic
    // relocation with RELATIVE type to this location is needed.
    if (getConfig().isSharedLibraryOrPIE()) {
      if (!checkDynamicRelocAllowed(Reloc, SourceSection, true))
        return;
      helper_DynRel_init(Obj, &Reloc, Rsym, Reloc.getTargetRef()->getFragment(),
                         Reloc.getTargetRef()->getOffset(), Reloc.getType(),
                         TargetBackend);
      Rsym->setReserved(Rsym->reserved() | ReserveRel);
      getTarget().checkAndSetHasTextRel(SourceSection);
    }
    return;
  }

  case RelocationScanKind::GOT: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;
    // If building PIC object, a dynamic relocation with
    // type RELATIVE is needed to relocate this GOT entry.
    CreateGOT(Obj, Reloc, getConfig().isSharedLibraryOrPIE(), TargetBackend,
              getConfig().isNonPIEExecutable());
    // set GOT bit
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::TLSIE: {
    if (Rsym->reserved() & ReserveGOT)
      return;

    // Dont use a GOT, convert the instruction.
    if (getConfig().isStaticLink())
      return;
    AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_IE, Rsym);
    if (getConfig().isBuildingExecutable()) {
      G->setValueType(GOT::TLSStaticSymbolValue);
      if (Rsym->reserved() == Relocator::None)
        Rsym->setReserved(Rsym->reserved() | ReserveGOT);
      return;
    }
    helper_DynRel_init(Obj, &Reloc, Rsym, G, 0x0,
                       llvm::ELF::R_AARCH64_TLS_TPREL64, TargetBackend);
    TargetBackend.setHasStaticTLS();
    if (Rsym->reserved() == Relocator::None)
      Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::TLSDESC: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;

    if (getConfig().isStaticLink() || getConfig().isBuildingExecutable()) {
      AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_IE, Rsym);
      Rsym->setReserved(Rsym->reserved() | ReserveGOT);
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_DESC, Rsym);
    helper_DynRel_init(Obj, &Reloc, Rsym, G->getFirst(), 0x0,
                       llvm::ELF::R_AARCH64_TLSDESC, TargetBackend);
    if (Rsym->reserved() == Relocator::None)
      Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::None:
  case RelocationScanKind::Prel:
  case RelocationScanKind::Branch:
  case RelocationScanKind::Adr:
    break;
  }
}

void AArch64Relocator::scanGlobalReloc(InputFile &SourceInput,
                                       Relocation &Reloc,
                                       eld::IRBuilder &Builder,
                                       ELFSection &SourceSection,
                                       CopyRelocs &CopyRelocs) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&SourceInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = Reloc.getSymInfo();
  if (Rsym && Rsym->isIFunc() && getConfig().isStaticLink())
    return handleScanForNonPreemptibleIFunc(Reloc, Obj);
  switch (getRelocationScanKind(Reloc.getType())) {
  case RelocationScanKind::Absolute: {
    bool IsAuthAbs = Reloc.getType() == llvm::ELF::R_AARCH64_AUTH_ABS64;
    // Absolute relocation type, symbol may needs PLT entry or
    // dynamic relocation entry
    bool IsSymbolPreemptible = TargetBackend.isSymbolPreemptible(*Rsym);
    if (IsSymbolPreemptible && (Rsym->getType() == ResolveInfo::Function)) {
      // create plt for this symbol if it does not have one
      if (!(Rsym->reserved() & ReservePLT)) {
        // Symbol needs PLT entry, we need a PLT entry
        // and the corresponding GOT and dynamic relocation entry
        // in .got and .rel.plt.
        TargetBackend.createPLT(Rsym);
        // set PLT bit
        Rsym->setReserved(Rsym->reserved() | ReservePLT);
      }
    }

    if (relocNeedsDynRel(Reloc)) {
      // symbol needs dynamic relocation entry, set up the dynrel entry
      if (getTarget().symbolNeedsCopyReloc(Reloc, *Rsym)) {
        // PAuth spec 5.3:
        // "PAUTHELF64 does not support the R_AARCH64_COPY relocation
        // for signed pointers"
        if (IsAuthAbs) {
          getConfig().raise(Diag::non_pic_relocation)
              << getName(Reloc.getType()) << Reloc.getSymInfo()->getNameData()
              << Reloc.getSourcePath(getConfig().getOptions());
          TargetBackend.getModule().setFailure(true);
          return;
        }
        // check if the option -z nocopyreloc is given
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << Rsym->getNameData() << SourceInput.getInput()->decoratedPath()
              << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        CopyRelocs.insert(Rsym);
      } else {
        if (!checkDynamicRelocAllowed(Reloc, SourceSection, true))
          return;
        // set Rel bit
        Rsym->setReserved(Rsym->reserved() | ReserveRel);
        getTarget().checkAndSetHasTextRel(SourceSection);
        // set up the dyn rel directly
        Relocation::Type RelType;
        if (IsSymbolPreemptible) {
          RelType = Reloc.getType();
        } else {
          RelType = IsAuthAbs ? llvm::ELF::R_AARCH64_AUTH_RELATIVE
                              : llvm::ELF::R_AARCH64_RELATIVE;
        }
        helper_DynRel_init(
            Obj, &Reloc, Rsym, Reloc.getTargetRef()->getFragment(),
            Reloc.getTargetRef()->getOffset(), RelType, TargetBackend);
      }
    }
  }
    return;

  case RelocationScanKind::Prel: {
    bool IsSymbolPreemptible = TargetBackend.isSymbolPreemptible(*Rsym);
    if (IsSymbolPreemptible) {
      if ((Rsym->getType() == ResolveInfo::Function) &&
          !getConfig().isSharedLibraryOrPIE()) {
        // create plt for this symbol if it does not have one
        if (!(Rsym->reserved() & ReservePLT)) {
          // Symbol needs PLT entry, we need a PLT entry
          // and the corresponding GOT and dynamic relocation entry
          // in .got and .rel.plt.
          TargetBackend.createPLT(Rsym);
          // set PLT bit
          Rsym->setReserved(Rsym->reserved() | ReservePLT);
        }
      }
    }

    if (relocNeedsDynRel(Reloc) &&
        getTarget().symbolNeedsCopyReloc(Reloc, *Rsym)) {
      // check if the option -z nocopyreloc is given
      if (getConfig().getOptions().hasNoCopyReloc()) {
        getConfig().raise(Diag::copyrelocs_is_error)
            << Rsym->getNameData() << SourceInput.getInput()->decoratedPath()
            << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
        return;
      }
      CopyRelocs.insert(Rsym);
    }
    return;
  }

  case RelocationScanKind::Branch: {
    // return if we already create plt for this symbol
    if (Rsym->reserved() & ReservePLT)
      return;

    // if symbol is defined in the output file and it's not
    // preemptible, no need plt
    if (!getTarget().isSymbolPreemptible(*Rsym)) {
      return;
    }

    // Symbol needs PLT entry, we need to reserve a PLT entry
    // and the corresponding GOT and dynamic relocation entry
    // in .got and .rel.plt.
    TargetBackend.createPLT(Rsym);
    // set PLT bit
    Rsym->setReserved(Rsym->reserved() | ReservePLT);
    return;
  }

  case RelocationScanKind::Adr: {
    if (relocNeedsDynRel(Reloc)) {
      if (getTarget().symbolNeedsCopyReloc(Reloc, *Rsym)) {
        // check if the option -z nocopyreloc is given
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << Rsym->getNameData() << SourceInput.getInput()->decoratedPath()
              << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }

        CopyRelocs.insert(Rsym);
      }
    }
    bool IsSymbolPreemptible = TargetBackend.isSymbolPreemptible(*Rsym);
    if (IsSymbolPreemptible) {
      // create plt for this symbol if it does not have one
      if ((Rsym->getType() == ResolveInfo::Function) &&
          !(Rsym->reserved() & ReservePLT)) {
        // Symbol needs PLT entry, we need a PLT entry
        // and the corresponding GOT and dynamic relocation entry
        // in .got and .rel.plt.
        TargetBackend.createPLT(Rsym);
        // set PLT bit
        Rsym->setReserved(Rsym->reserved() | ReservePLT);
      }
    }
    return;
  }

  case RelocationScanKind::GOT: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;

    // if the symbol cannot be fully resolved at link time, then we need a
    // dynamic relocation
    CreateGOT(Obj, Reloc, !getConfig().isStaticLink(), TargetBackend,
              getConfig().isNonPIEExecutable());
    // set GOT bit
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::TLSIE: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;

    // set up the got and the corresponding rel entry
    AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_IE, Rsym);
    if (getConfig().isStaticLink() ||
        (getConfig().isBuildingExecutable() &&
         !TargetBackend.isSymbolPreemptible(*Rsym))) {
      Rsym->setReserved(Rsym->reserved() | ReserveGOT);
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    helper_DynRel_init(Obj, &Reloc, Rsym, G, 0x0,
                       llvm::ELF::R_AARCH64_TLS_TPREL64, TargetBackend);
    TargetBackend.setHasStaticTLS();
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::TLSDESC: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;

    if (getConfig().isStaticLink() ||
        (getConfig().isBuildingExecutable() &&
         !TargetBackend.isSymbolPreemptible(*Rsym))) {
      AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_IE, Rsym);
      Rsym->setReserved(Rsym->reserved() | ReserveGOT);
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    AArch64GOT *G = TargetBackend.createGOT(GOT::TLS_DESC, Rsym);
    helper_DynRel_init(Obj, &Reloc, Rsym, G->getFirst(), 0x0,
                       llvm::ELF::R_AARCH64_TLSDESC, TargetBackend);
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  };

  case RelocationScanKind::None:
    break;
  }
}

void AArch64Relocator::partialScanRelocation(Relocation &Reloc,
                                             const ELFSection &SourceSection) {
  Reloc.updateAddend(this->getModule(), getConfig());

  // if we meet a section symbol
  if (Reloc.getSymInfo()->getType() == ResolveInfo::Section) {
    LDSymbol *InputSym = Reloc.getSymInfo()->getOutputSymbol();

    // 1. update the relocation target offset
    assert(InputSym->hasFragRef());
    // 2. get the output ELFSection which the symbol defined in
    ELFSection *out_sect = InputSym->getFragRef()->getOutputELFSection();

    ResolveInfo *SymInfo = this->getModule().getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    Reloc.setSymInfo(SymInfo);
  }
}

void AArch64Relocator::scanNonAllocReloc(Relocation &Reloc,
                                         ELFSection &Section) {
  // Cannot have authenticated relocations in non-alloc sections (like .debug)
  if (!isAuthReloc(Reloc))
    return;
  std::lock_guard<std::mutex> RelocGuard(RelocationMutex);
  getConfig().raise(Diag::reloc_nonalloc_section)
      << getName(Reloc.getType()) << Reloc.getSymInfo()->getNameData()
      << Section.getDecoratedName(getConfig().getOptions());
  TargetBackend.getModule().setFailure(true);
}

bool AArch64Relocator::needsSerialScan(const Relocation &Reloc,
                                       const ELFSection &) const {
  ResolveInfo *Sym = Reloc.getSymInfo();
  const bool IsLocal = Sym->isLocal();

  if (!IsLocal && Sym->isIFunc() && getConfig().isStaticLink())
    return true;

  switch (getRelocationScanKind(Reloc.getType())) {
  case RelocationScanKind::Absolute:
    if (Reloc.getType() == llvm::ELF::R_AARCH64_AUTH_ABS64)
      return true;
    return getConfig().isSharedLibraryOrPIE() ||
           (!IsLocal && TargetBackend.isSymbolPreemptible(*Sym));
  case RelocationScanKind::Prel:
  case RelocationScanKind::Branch:
  case RelocationScanKind::Adr:
    return !IsLocal && TargetBackend.isSymbolPreemptible(*Sym);
  case RelocationScanKind::GOT:
  case RelocationScanKind::TLSDESC:
    return true;
  case RelocationScanKind::TLSIE:
    return !IsLocal || !getConfig().isStaticLink();
  case RelocationScanKind::None:
    return false;
  }
}

AArch64Relocator::RelocationScanKind
AArch64Relocator::getRelocationScanKind(Relocation::Type Type) const {
  switch (Type) {
  case llvm::ELF::R_AARCH64_AUTH_ABS64:
  case llvm::ELF::R_AARCH64_ABS64:
  case llvm::ELF::R_AARCH64_ABS32:
  case llvm::ELF::R_AARCH64_ABS16:
    return RelocationScanKind::Absolute;
  case llvm::ELF::R_AARCH64_PREL64:
  case llvm::ELF::R_AARCH64_PREL32:
  case llvm::ELF::R_AARCH64_PREL16:
    return RelocationScanKind::Prel;
  case llvm::ELF::R_AARCH64_CONDBR19:
  case llvm::ELF::R_AARCH64_JUMP26:
  case llvm::ELF::R_AARCH64_CALL26:
    return RelocationScanKind::Branch;
  case llvm::ELF::R_AARCH64_ADR_PREL_PG_HI21:
  case R_AARCH64_ADR_PREL_PG_HI21_NC:
    return RelocationScanKind::Adr;
  case llvm::ELF::R_AARCH64_ADR_GOT_PAGE:
  case llvm::ELF::R_AARCH64_LD64_GOT_LO12_NC:
  case llvm::ELF::R_AARCH64_LD64_GOTPAGE_LO15:
    return RelocationScanKind::GOT;
  case llvm::ELF::R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21:
  case llvm::ELF::R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC:
    return RelocationScanKind::TLSIE;
  case llvm::ELF::R_AARCH64_TLSDESC_ADR_PAGE21:
  case llvm::ELF::R_AARCH64_TLSDESC_LD64_LO12:
  case llvm::ELF::R_AARCH64_TLSDESC_ADD_LO12:
    return RelocationScanKind::TLSDESC;
  default:
    return RelocationScanKind::None;
  }
}

void AArch64Relocator::scanDeferredRelocation(InputFile &Input,
                                              Relocation &Reloc,
                                              ELFSection &Section,
                                              CopyRelocs &CopyRelocSet) {
  if (Reloc.getSymInfo()->isLocal())
    scanLocalReloc(Input, Reloc, Section);
  else
    scanGlobalReloc(Input, Reloc, *getModule().getIRBuilder(), Section,
                    CopyRelocSet);
}

//===----------------------------------------------------------------------===//
// Each relocation function implementation
//===----------------------------------------------------------------------===//

// R_AARCH64_NONE
Relocator::Result none(Relocation &Reloc, AArch64Relocator &Parent) {
  return Relocator::OK;
}

Relocator::Result unsupport(Relocation &Reloc, AArch64Relocator &Parent) {
  return Relocator::Unsupport;
}

// R_AARCH64_ABS64: S + A
// R_AARCH64_ABS32: S + A
// R_AARCH64_ABS16: S + A
// R_AARCH64_AUTH_ABS64: PAUTH(S + A)
Relocator::Result abs(Relocation &Reloc, AArch64Relocator &Parent) {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord S;
  if (LLVM_UNLIKELY(Rsym && Rsym->isIFunc() &&
                    Parent.getConfig().isStaticLink())) {
    AArch64PLT *P = Parent.getTarget().findEntryInPLT(Rsym);
    S = P->getAddr(Parent.getConfig().getDiagEngine());
    // Create GOT slot for rsym with the fragment reference of P
  } else
    S = Parent.getSymValue(&Reloc);

  bool IsAuthAbs = Reloc.getType() == llvm::ELF::R_AARCH64_AUTH_ABS64;
  ELFSection *TargetSect = Reloc.getTargetRef()->getOutputELFSection();
  // If the flag of target section is not ALLOC, we will not scan this
  // relocation but perform static relocation. (e.g., applying .debug section)
  if (!TargetSect->isAlloc()) {
    // Making sure it's already handled during relocations scan
    assert(!IsAuthAbs);
    Reloc.getTarget() = S + A;
    return Relocator::OK;
  }

  if (Rsym && (Rsym->reserved() & Relocator::ReserveRel)) {
    // Handle authenticated pointer relocations:
    // - AUTH_RELATIVE: write only schema (dynamic linker adds address)
    // - AUTH_ABS64 (preemptible): skip writing (dynamic linker handles)
    // - AUTH_ABS64 (non-preemptible): write address + schema
    if (IsAuthAbs) {
      Relocation *Dynrel = Parent.getTarget().findRelativeReloc(&Reloc);
      // Only store the signing schema in the place for authenticated RELA
      if (Dynrel && (Dynrel->getType() == llvm::ELF::R_AARCH64_AUTH_RELATIVE)) {
        Reloc.getTarget() = getSigningSchema(Reloc);
        return Relocator::OK;
      }
    }
    if (Parent.getTarget().isSymbolPreemptible(*Rsym))
      return Relocator::OK;
  }

  if (Rsym && Rsym->reserved() & Relocator::ReservePLT)
    S = Parent.getTarget().findEntryInPLT(Rsym)->getAddr(
        Parent.getConfig().getDiagEngine());

  if (Rsym && Rsym->isWeakUndef()) {
    // PAuth spec 8.1.1:
    // "if the target symbol is an undefined weak reference, the result of
    // the relocation is 0 (nullptr) regardless of the signing schema"
    if (IsAuthAbs) {
      Reloc.getTarget() = 0;
      return Relocator::OK;
    }
    if (Parent.getConfig().isNonPIEExecutable())
      S = 0;
  }

  switch (Reloc.getType()) {
  case llvm::ELF::R_AARCH64_ABS32:
  case llvm::ELF::R_AARCH64_AUTH_ABS64:
    if (!llvm::isUInt<32>(S + A) && !llvm::isInt<32>(S + A))
      return emitSignedOrUnsignedRangeOverflow(Reloc, Parent, S + A, 32);
    break;
  case llvm::ELF::R_AARCH64_ABS16:
    if (!llvm::isUInt<16>(S + A) && !llvm::isInt<16>(S + A))
      return emitSignedOrUnsignedRangeOverflow(Reloc, Parent, S + A, 16);
    break;
  default:
    break;
  }

  // A local symbol may need RELATIVE Type dynamic relocation
  // perform static relocation
  if (IsAuthAbs)
    Reloc.getTarget() = static_cast<uint32_t>(S + A) | getSigningSchema(Reloc);
  else
    Reloc.getTarget() = S + A;
  return Relocator::OK;
}

// R_AARCH64_PREL64: S + A - P
// R_AARCH64_PREL32: S + A - P
// R_AARCH64_PREL16: S + A - P
Relocator::Result rel(Relocation &Reloc, AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Relocator::Address S = Parent.getSymValue(&Reloc);
  // similar to how we have handled getSymValue, and geSymInfo.
  // take relocation as an argument.
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord P = Reloc.place(Parent.getModule(), Parent.getConfig());

  if (llvm::ELF::R_AARCH64_PREL64 != Reloc.getType())
    A += Reloc.getTarget() & get_mask(Parent.getSize(Reloc.getType()));
  else
    A += Reloc.getTarget();

  ELFSection *TargetSect = Reloc.getTargetRef()->getOutputELFSection();
  // If the flag of target section is not ALLOC, we will not scan this
  // relocation but perform static relocation. (e.g., applying .debug section)
  if (TargetSect->isAlloc()) {
    // if plt entry exists, the S value is the plt entry address
    if (!Rsym->isLocal()) {
      if (Rsym->reserved() & Relocator::ReservePLT) {
        S = Parent.getTarget().findEntryInPLT(Rsym)->getAddr(DiagEngine);
      }
    }
  }

  Relocator::DWord X = S + A - P;
  Reloc.getTarget() = X;

  if (llvm::ELF::R_AARCH64_PREL64 != Reloc.getType() &&
      helper_check_signed_overflow(X, Parent.getSize(Reloc.getType())))
    return checkSignedRange(Reloc, Parent, X, Parent.getSize(Reloc.getType()));
  return Relocator::OK;
}

// R_AARCH64_ADD_ABS_LO12_NC: S + A
Relocator::Result add_abs_lo12(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::Address Value = 0x0;
  Relocator::Address S = Parent.getSymValue(&Reloc);
  Relocator::DWord A = Reloc.getAddend();

  // S depends on PLT exists or not
  if (Reloc.getSymInfo()->reserved() & Relocator::ReservePLT)
    S = Parent.getTarget()
            .findEntryInPLT(Reloc.getSymInfo())
            ->getAddr(Parent.getConfig().getDiagEngine());

  Value = helper_get_page_offset(S + A);
  Reloc.getTarget() = helper_reencode_add_imm(Reloc.getTarget(), Value);

  return Relocator::OK;
}

// R_AARCH64_ADR_PREL_PG_HI21: ((PG(S + A) - PG(P)) >> 12)
// R_AARCH64_ADR_PREL_PG_HI21_NC: ((PG(S + A) - PG(P)) >> 12)
Relocator::Result adr_prel_pg_hi21(Relocation &Reloc,
                                   AArch64Relocator &Parent) {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Relocator::Address S = Parent.getSymValue(&Reloc);
  // if plt entry exists, the S value is the plt entry address
  if (Rsym->reserved() & Relocator::ReservePLT) {
    S = Parent.getTarget().findEntryInPLT(Rsym)->getAddr(
        Parent.getConfig().getDiagEngine());
  }
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord P = Reloc.place(Parent.getModule(), Parent.getConfig());
  Relocator::DWord X =
      helper_get_page_address(S + A) - helper_get_page_address(P);

  if (Reloc.getType() == llvm::ELF::R_AARCH64_ADR_PREL_PG_HI21) {
    Relocator::Result R = checkSignedRange(Reloc, Parent, X, 33);
    if (R != Relocator::OK)
      return R;
  }

  Reloc.getTarget() = helper_reencode_adr_imm(Reloc.getTarget(), (X >> 12));

  return Relocator::OK;
}

// R_AARCH64_ADR_PREL_LO21: (S + A) - P
Relocator::Result adr_prel_lo21(Relocation &Reloc, AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Relocator::Address S = Parent.getSymValue(&Reloc);
  // if plt entry exists, the S value is the plt entry address
  if (Rsym->reserved() & Relocator::ReservePLT) {
    S = Parent.getTarget().findEntryInPLT(Rsym)->getAddr(DiagEngine);
  }
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord P = Reloc.place(Parent.getModule(), Parent.getConfig());

  Relocator::DWord X = S + A - P;

  Relocator::Result R = checkSignedRange(Reloc, Parent, X, 21);
  if (R != Relocator::OK)
    return R;

  Reloc.getTarget() = helper_reencode_adr_imm(Reloc.getTarget(), X);

  return Relocator::OK;
}

// R_AARCH64_LD_PREL_LO19: (S + A) - P
Relocator::Result ld_prel_lo19(Relocation &Reloc, AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Relocator::Address S = Parent.getSymValue(&Reloc);
  // if plt entry exists, the S value is the plt entry address
  if (Rsym->reserved() & Relocator::ReservePLT) {
    S = Parent.getTarget().findEntryInPLT(Rsym)->getAddr(DiagEngine);
  }
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord P = Reloc.place(Parent.getModule(), Parent.getConfig());

  Relocator::DWord X = S + A - P;

  if (X & 0x3) {
    DiagEngine->raise(Diag::error_reloc_not_aligned)
        << Parent.getName(Reloc.getType()) << Reloc.getSymInfo()->getNameData()
        << Reloc.getSourcePath(Parent.getConfig().getOptions()) << "4"
        << ("PC-relative offset 0x" + llvm::utohexstr(X));
    return Relocator::BadReloc;
  }

  Relocator::Result R = checkSignedRange(Reloc, Parent, X, 21);
  if (R != Relocator::OK)
    return R;

  Reloc.getTarget() = helper_reencode_ld_literal_19(Reloc.getTarget(), X >> 2);

  return Relocator::OK;
}

// R_AARCH64_CALL26: S + A - P
// R_AARCH64_JUMP26: S + A - P
Relocator::Result call(Relocation &Reloc, AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  // If target is undefined weak symbol, we only need to jump to the
  // next instruction unless it has PLT entry. Rewrite instruction
  // to NOP.
  if (Reloc.getSymInfo()->isWeak() && Reloc.getSymInfo()->isUndef() &&
      !Reloc.getSymInfo()->isDyn() &&
      !(Reloc.getSymInfo()->reserved() & Relocator::ReservePLT)) {
    // change target to NOP
    Reloc.getTarget() = 0xd503201f;
    return Relocator::OK;
  }

  Relocator::Address S = Parent.getSymValue(&Reloc);
  Relocator::DWord A = Reloc.getAddend();
  Relocator::Address P = Reloc.place(Parent.getModule(), Parent.getConfig());

  // S depends on PLT exists or not
  if (Reloc.getSymInfo()->reserved() & Relocator::ReservePLT)
    S = Parent.getTarget()
            .findEntryInPLT(Reloc.getSymInfo())
            ->getAddr(DiagEngine);

  Relocator::DWord X = S + A - P;

  if (X & 0x3) {
    DiagEngine->raise(Diag::error_reloc_not_aligned)
        << Parent.getName(Reloc.getType()) << Reloc.getSymInfo()->getNameData()
        << Reloc.getSourcePath(Parent.getConfig().getOptions()) << "4"
        << ("PC-relative offset 0x" + llvm::utohexstr(X));
    return Relocator::BadReloc;
  }

  Relocator::Result R =
      checkSignedRange(Reloc, Parent, llvm::bit_cast<int64_t>(X), 28);
  if (R != Relocator::OK)
    return R;

  Reloc.getTarget() =
      helper_reencode_branch_offset_26(Reloc.getTarget(), X >> 2);

  return Relocator::OK;
}

// R_AARCH64_CONDBR19: S + A - P
Relocator::Result condbr(Relocation &Reloc, AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  // If target is undefined weak symbol, we only need to jump to the
  // next instruction unless it has PLT entry. Rewrite instruction
  // to NOP.
  if (Reloc.getSymInfo()->isWeak() && Reloc.getSymInfo()->isUndef() &&
      !Reloc.getSymInfo()->isDyn() &&
      !(Reloc.getSymInfo()->reserved() & Relocator::ReservePLT)) {
    // change target to NOP
    Reloc.getTarget() = 0xd503201f;
    return Relocator::OK;
  }

  Relocator::Address S = Parent.getSymValue(&Reloc);
  Relocator::DWord A = Reloc.getAddend();
  Relocator::Address P = Reloc.place(Parent.getModule(), Parent.getConfig());

  // S depends on PLT exists or not
  if (Reloc.getSymInfo()->reserved() & Relocator::ReservePLT)
    S = Parent.getTarget()
            .findEntryInPLT(Reloc.getSymInfo())
            ->getAddr(DiagEngine);

  Relocator::DWord X = S + A - P;

  if (Reloc.getType() == llvm::ELF::R_AARCH64_CONDBR19) {
    if (!llvm::isInt<21>(X))
      return checkSignedRange(Reloc, Parent, X, 21);
    Reloc.getTarget() =
        helper_reencode_cond_branch_ofs_19(Reloc.getTarget(), X >> 2);
  } else if (Reloc.getType() == llvm::ELF::R_AARCH64_TSTBR14) {
    if (!llvm::isInt<16>(X))
      return checkSignedRange(Reloc, Parent, X, 16);
    Reloc.getTarget() = helper_reencode_tbz_imm_14(Reloc.getTarget(), X >> 2);
  }

  return Relocator::OK;
}

// R_AARCH64_ADR_GOT_PAGE: Page(G(GDAT(S+A))) - Page(P)
Relocator::Result adr_got_page(Relocation &Reloc, AArch64Relocator &Parent) {
  LinkerConfig &Config = Parent.getConfig();
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  ResolveInfo *SymInfo = Reloc.getSymInfo();
  bool IsStaticIFunc = SymInfo->isIFunc() && Config.isStaticLink();
  if ((!IsStaticIFunc && !(SymInfo->reserved() & Relocator::ReserveGOT)) ||
      (IsStaticIFunc && !(SymInfo->reserved() & Relocator::ReservePLT))) {
    return Relocator::BadReloc;
  }
  Relocator::Address GOTS;
  if (LLVM_UNLIKELY(IsStaticIFunc)) {
    AArch64GOT *G = Parent.getTarget().findEntryInGOT(Reloc.getSymInfo());
    if (G)
      GOTS = G->getAddr(Parent.getConfig().getDiagEngine());
    else {
      AArch64PLT *PLT = Parent.getTarget().findEntryInPLT(SymInfo);
      ASSERT(PLT, "Must not be null!");
      GOTS = PLT->getGOT()->getAddr(Parent.getConfig().getDiagEngine());
    }
  } else {
    GOTS = Parent.getTarget()
               .findEntryInGOT(Reloc.getSymInfo())
               ->getAddr(DiagEngine);
  }
  Relocator::DWord A = Reloc.getAddend();
  Relocator::Address P = Reloc.place(Parent.getModule(), Parent.getConfig());
  Relocator::DWord X =
      helper_get_page_address(GOTS + A) - helper_get_page_address(P);

  Reloc.getTarget() = helper_reencode_adr_imm(Reloc.getTarget(), (X >> 12));

  // setup relocation addend if needed
  return Relocator::OK;
}

// R_AARCH64_LD64_GOT_LO12_NC: G(GDAT(S))
Relocator::Result ld64_got_lo12(Relocation &Reloc, AArch64Relocator &Parent) {
  ResolveInfo *SymInfo = Reloc.getSymInfo();
  LinkerConfig &Config = Parent.getConfig();
  bool IsStaticIFunc = SymInfo->isIFunc() && Config.isStaticLink();
  if ((!IsStaticIFunc &&
       !(Reloc.getSymInfo()->reserved() & Relocator::ReserveGOT)) ||
      (IsStaticIFunc && !(SymInfo->reserved() & Relocator::ReservePLT))) {
    return Relocator::BadReloc;
  }

  Relocator::Address GOTS;

  if (LLVM_UNLIKELY(IsStaticIFunc)) {
    AArch64GOT *G = Parent.getTarget().findEntryInGOT(Reloc.getSymInfo());
    if (G)
      GOTS = G->getAddr(Parent.getConfig().getDiagEngine());
    else {
      AArch64PLT *PLT = Parent.getTarget().findEntryInPLT(SymInfo);
      ASSERT(PLT, "Must not be null!");
      GOTS = PLT->getGOT()->getAddr(Parent.getConfig().getDiagEngine());
    }
  } else {
    GOTS = Parent.getTarget()
               .findEntryInGOT(Reloc.getSymInfo())
               ->getAddr(Parent.getConfig().getDiagEngine());
  }

  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord X = helper_get_page_offset(GOTS + A);

  Reloc.getTarget() = helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 3));

  return Relocator::OK;
}

// R_AARCH64_LD64_GOTPAGE_LO15: G(GDAT(S)) - Page(GOT)
Relocator::Result ld64_gotpage_lo15(Relocation &Reloc,
                                    AArch64Relocator &Parent) {
  if (!(Reloc.getSymInfo()->reserved() & Relocator::ReserveGOT)) {
    return Relocator::BadReloc;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(Parent.getConfig().getDiagEngine());
  Relocator::Address GOTORG =
      Parent.getTarget().getGOT()->getOutputSection()->getSection()->getAddr();
  Relocator::DWord X = GOTS - helper_get_page_address(GOTORG);

  if ((X & 7) != 0 || X >= (1ULL << 15)) {
    return Relocator::BadReloc;
  }

  Reloc.getTarget() = helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 3));

  return Relocator::OK;
}

// R_AARCH64_LDST8_ABS_LO12_NC: S + A
// R_AARCH64_LDST16_ABS_LO12_NC: S + A
// R_AARCH64_LDST32_ABS_LO12_NC: S + A
// R_AARCH64_LDST64_ABS_LO12_NC: S + A
// R_AARCH64_LDST128_ABS_LO12_NC: S + A
Relocator::Result ldst_abs_lo12(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::Address S = Parent.getSymValue(&Reloc);
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord X = helper_get_page_offset(S + A);

  switch (Reloc.getType()) {
  case llvm::ELF::R_AARCH64_LDST8_ABS_LO12_NC:
    Reloc.getTarget() = helper_reencode_ldst_pos_imm(Reloc.getTarget(), X);
    break;
  case llvm::ELF::R_AARCH64_LDST16_ABS_LO12_NC:
    Reloc.getTarget() =
        helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 1));
    break;
  case llvm::ELF::R_AARCH64_LDST32_ABS_LO12_NC:
    Reloc.getTarget() =
        helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 2));
    break;
  case llvm::ELF::R_AARCH64_LDST64_ABS_LO12_NC:
    Reloc.getTarget() =
        helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 3));
    break;
  case llvm::ELF::R_AARCH64_LDST128_ABS_LO12_NC:
    Reloc.getTarget() =
        helper_reencode_ldst_pos_imm(Reloc.getTarget(), (X >> 4));
    break;
  default:
    break;
  }
  return Relocator::OK;
}

// R_AARCH64_MOVW_UABS_G0: S + A
// R_AARCH64_MOVW_UABS_G0_NC: S + A
// R_AARCH64_MOVW_UABS_G1: S + A
// R_AARCH64_MOVW_UABS_G1_NC: S + A
// R_AARCH64_MOVW_UABS_G2: S + A
// R_AARCH64_MOVW_UABS_G2_NC: S + A
// R_AARCH64_MOVW_UABS_G3: S + A
// R_AARCH64_MOVW_SABS_G0: S + A
// R_AARCH64_MOVW_SABS_G1: S + A
// R_AARCH64_MOVW_SABS_G2: S + A
Relocator::Result movw_abs_g(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::Address S = Parent.getSymValue(&Reloc);
  Relocator::DWord A = Reloc.getAddend();
  Relocator::DWord X = S + A;

  switch (Reloc.getType()) {
  case llvm::ELF::R_AARCH64_MOVW_UABS_G0:
    if (!llvm::isUInt<16>(X))
      return reportUnsignedOverflow(Reloc, Parent, X, 16);
    LLVM_FALLTHROUGH;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G0_NC:
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), (X & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G1:
    if (!llvm::isUInt<32>(X))
      return reportUnsignedOverflow(Reloc, Parent, X, 32);
    LLVM_FALLTHROUGH;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G1_NC:
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), ((X >> 16) & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G2:
    if (!llvm::isUInt<48>(X))
      return reportUnsignedOverflow(Reloc, Parent, X, 48);
    LLVM_FALLTHROUGH;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G2_NC:
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), ((X >> 32) & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_UABS_G3:
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), ((X >> 48) & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_SABS_G0:
    if (!llvm::isInt<17>((X)))
      return checkSignedRange(Reloc, Parent, X, 17);
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), (X & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_SABS_G1:
    if (!llvm::isInt<33>((X)))
      return checkSignedRange(Reloc, Parent, X, 33);
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), ((X >> 16) & 0xFFFF));
    break;
  case llvm::ELF::R_AARCH64_MOVW_SABS_G2:
    if (!llvm::isInt<49>((X)))
      return checkSignedRange(Reloc, Parent, X, 49);
    Reloc.getTarget() =
        helper_reencode_movzk_imm(Reloc.getTarget(), ((X >> 32) & 0xFFFF));
    break;
  default:
    return Relocator::Unsupport;
  }
  return Relocator::OK;
}

// R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21 : PAGE(G(GTPREL(S+A))) - PAGE(P)
Relocator::Result tls_gottprel_page(Relocation &Reloc,
                                    AArch64Relocator &Parent) {
  DiagnosticEngine *DiagEngine = Parent.getConfig().getDiagEngine();
  Relocator::DWord A = Reloc.getAddend();

  if (!(Reloc.getSymInfo()->reserved() & Relocator::ReserveGOT)) {
    Relocator::DWord X =
        Parent.getSymValue(&Reloc) + AArch64LDBackend::getStaticTCBSize();
    // Convert to movz
    uint32_t Movz = 0xD2A00000 | (Reloc.getTarget() & 0x0000001F);
    Reloc.getTarget() = helper_reencode_movzk_imm(Movz, X >> 16);
    return Relocator::OK;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(DiagEngine);
  Relocator::Address P = Reloc.place(Parent.getModule(), Parent.getConfig());
  Relocator::DWord GX =
      helper_get_page_address(GOTS + A) - helper_get_page_address(P);

  Reloc.getTarget() = helper_reencode_adr_imm(Reloc.getTarget(), GX >> 12);

  return Relocator::OK;
}

// R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC : G(GTPREL(S+A))
Relocator::Result tls_gottprel_lo(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::DWord A = Reloc.getAddend();

  if (!(Reloc.getSymInfo()->reserved() & Relocator::ReserveGOT)) {
    Relocator::DWord X =
        Parent.getSymValue(&Reloc) + AArch64LDBackend::getStaticTCBSize();
    // Convert to movk
    uint32_t Movk = 0xF2800000 | (Reloc.getTarget() & 0x0000001F);
    Reloc.getTarget() = helper_reencode_movzk_imm(Movk, X);
    return Relocator::OK;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(Parent.getConfig().getDiagEngine());
  Relocator::DWord GX = helper_get_page_offset(GOTS + A);

  Reloc.getTarget() = helper_reencode_ldst_pos_imm(Reloc.getTarget(), GX >> 3);

  return Relocator::OK;
}

// R_AARCH64_TLSLE_ADD_TPREL_HI12
// R_AARCH64_TLSLE_ADD_TPREL_LO12
// R_AARCH64_TLSLE_ADD_TPREL_LO12_NC : TPREL(S+A)
Relocator::Result tls_tprel(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::DWord X =
      Parent.getSymValue(&Reloc) + AArch64LDBackend::getStaticTCBSize();

  if (Reloc.getType() == llvm::ELF::R_AARCH64_TLSLE_ADD_TPREL_HI12) {
    if (!llvm::isUInt<24>(X))
      return reportUnsignedOverflow(Reloc, Parent, X, 24);
    Reloc.getTarget() = helper_reencode_add_imm(Reloc.getTarget(), X >> 12);
  } else {
    // The _NC form takes the low 12 bits and has no overflow check.
    if (Reloc.getType() == llvm::ELF::R_AARCH64_TLSLE_ADD_TPREL_LO12 &&
        !llvm::isUInt<12>(X))
      return reportUnsignedOverflow(Reloc, Parent, X, 12);
    Reloc.getTarget() = helper_reencode_add_imm(Reloc.getTarget(), X);
  }
  return Relocator::OK;
}

// Returns true when a TLSDESC relocation was resolved statically at link
// time (i.e. the GOT entry holds a TP-relative offset, not a descriptor
// pair).  This happens for static executables and for non-preemptible
// symbols in dynamic executables; in both cases the TLSDESC instruction
// sequence must be converted to the IE movz/movk/nop pattern.
bool AArch64Relocator::isTLSDescStatic(Relocation &Reloc) const {
  if (!(Reloc.getSymInfo()->reserved() & Relocator::ReserveGOT))
    return true;
  AArch64GOT *G = getTarget().findEntryInGOT(Reloc.getSymInfo());
  return G && G->getValueType() == GOT::TLSStaticSymbolValue;
}

// R_AARCH64_TLSDESC_ADR_PAGE21 : PAGE(G(GTLSDESC(S+A))) - PAGE(P)
Relocator::Result tls_tlsdesc_page(Relocation &Reloc,
                                   AArch64Relocator &Parent) {
  Relocator::DWord A = Reloc.getAddend();

  if (Parent.isTLSDescStatic(Reloc)) {
    Relocator::DWord X =
        Parent.getSymValue(&Reloc) + AArch64LDBackend::getStaticTCBSize();
    // Convert to movz
    uint32_t Movz = 0xD2A00000 | (Reloc.getTarget() & 0x0000001F);
    Reloc.getTarget() = helper_reencode_movzk_imm(Movz, X >> 16);
    return Relocator::OK;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(Parent.getConfig().getDiagEngine());
  Relocator::Address P = Reloc.place(Parent.getModule(), Parent.getConfig());
  Relocator::DWord GX =
      helper_get_page_address(GOTS + A) - helper_get_page_address(P);

  Reloc.getTarget() = helper_reencode_adr_imm(Reloc.getTarget(), GX >> 12);

  return Relocator::OK;
}

// R_AARCH64_TLSDESC_LD64_LO12_NC : G(GTLSDESC(S+A))
Relocator::Result tls_tlsdesc_lo(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::DWord A = Reloc.getAddend();

  if (Parent.isTLSDescStatic(Reloc)) {
    Relocator::DWord X =
        Parent.getSymValue(&Reloc) + AArch64LDBackend::getStaticTCBSize();
    // Convert to movk with x0 as destination
    uint32_t Movk = 0xF2800000;
    Reloc.getTarget() = helper_reencode_movzk_imm(Movk, X);
    return Relocator::OK;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(Parent.getConfig().getDiagEngine());
  Relocator::DWord GX = helper_get_page_offset(GOTS + A);
  Reloc.getTarget() = helper_reencode_ldst_pos_imm(Reloc.getTarget(), GX >> 3);

  return Relocator::OK;
}

// R_AARCH64_TLSDESC_ADD_LO12_NC : G(GTLSDESC(S+A))
Relocator::Result tls_tlsdesc_add(Relocation &Reloc, AArch64Relocator &Parent) {
  Relocator::DWord A = Reloc.getAddend();
  if (Parent.isTLSDescStatic(Reloc)) {
    // Convert to nop
    Reloc.getTarget() = 0xD503201F;
    return Relocator::OK;
  }

  Relocator::Address GOTS = Parent.getTarget()
                                .findEntryInGOT(Reloc.getSymInfo())
                                ->getAddr(Parent.getConfig().getDiagEngine());
  Relocator::DWord GX = helper_get_page_offset(GOTS + A);
  Reloc.getTarget() = helper_reencode_add_imm(Reloc.getTarget(), GX);

  return Relocator::OK;
}

// R_AARCH64_TLSDESC_CALL
Relocator::Result tls_call(Relocation &Reloc, AArch64Relocator &Parent) {
  if (Parent.isTLSDescStatic(Reloc)) {
    // Convert to nop
    Reloc.getTarget() = 0xD503201F;
    return Relocator::OK;
  }

  return Relocator::OK;
}

// R_AARCH64_COPY_INSN
Relocator::Result copyInstruction(Relocation &Reloc, AArch64Relocator &Parent) {
  ResolveInfo *Rsym = Reloc.getSymInfo();
  Fragment *frag = Rsym->getOutputSymbol()->getFragRef()->getFragment();
  RegionFragment *rfrag = llvm::dyn_cast<RegionFragment>(frag);
  int64_t offset = Rsym->getOutputSymbol()->getFragRef()->getOffset();
  const char *data =
      rfrag->getRegion().data() + offset - AArch64InsnHelpers::InsnSize;
  uint32_t Insn = 0;
  std::memcpy((void *)&Insn, data, AArch64InsnHelpers::InsnSize);
  Reloc.getTarget() = Insn;
  return Relocator::OK;
}

void AArch64Relocator::handleScanForNonPreemptibleIFunc(Relocation &R,
                                                        ELFObjectFile *Obj) {
  ResolveInfo *RI = R.getSymInfo();
  Relocator::Type RType = R.getType();
  bool IsValidRelocForIFunc =
      isGOTBasedInstrRelocation(RType) || isAbsDataRelocation(RType) ||
      isPRelAdrRelocation(RType) || isControlFlowRelocation(RType);
  if (!IsValidRelocForIFunc) {
    getConfig().raise(Diag::warn_invalid_reloc_for_ifunc)
        << getName(R.getType())
        << RI->getDecoratedName(getConfig().getOptions().shouldDemangle());
  }

  if (isUnsupportedIFuncRelocation(R.getType())) {
    getConfig().raise(Diag::warn_unsupported_reloc_for_ifunc)
        << getName(R.getType())
        << RI->getDecoratedName(getConfig().getOptions().shouldDemangle());
  }
  if (isGOTBasedInstrRelocation(R.getType()))
    RI->setIFuncNeedsGOT();
  if (isAbsDataRelocation(R.getType()) || isPRelAdrRelocation(R.getType()))
    RI->setIFuncDirectRef();
  if (RI->reserved() & Relocator::ReservePLT)
    return;
  TargetBackend.createPLT(RI, /*isIRelative=*/true);
  RI->setReserved(RI->reserved() | Relocator::ReservePLT);
}

bool AArch64Relocator::isGOTBasedInstrRelocation(
    Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_AARCH64_ADR_GOT_PAGE:
  case llvm::ELF::R_AARCH64_LD64_GOT_LO12_NC:
  case llvm::ELF::R_AARCH64_LD64_GOTPAGE_LO15:
    return true;
  // These relocations are UNSUPPORTED for now!
  case llvm::ELF::R_AARCH64_GOT_LD_PREL19:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G0:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G0_NC:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G1:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G1_NC:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G2:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G2_NC:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G3:
    llvm_unreachable("Unsupported relocations should not reach here!");
  }
  return false;
}

bool AArch64Relocator::isAbsDataRelocation(Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_AARCH64_ABS16:
  case llvm::ELF::R_AARCH64_ABS32:
  case llvm::ELF::R_AARCH64_ABS64:
    return true;
  }
  return false;
}

bool AArch64Relocator::isPRelAdrRelocation(Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_AARCH64_ADR_PREL_PG_HI21:
  case R_AARCH64_ADR_PREL_PG_HI21_NC:
  case llvm::ELF::R_AARCH64_ADR_PREL_LO21:
  case llvm::ELF::R_AARCH64_ADD_ABS_LO12_NC:
    return true;
  }
  return false;
}

bool AArch64Relocator::isUnsupportedIFuncRelocation(
    Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G0:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G0_NC:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G1:
  case llvm::ELF::R_AARCH64_MOVW_UABS_G1_NC:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G2:
  case llvm::ELF::R_AARCH64_MOVW_GOTOFF_G3:
  case llvm::ELF::R_AARCH64_PREL16:
  case llvm::ELF::R_AARCH64_PREL32:
  case llvm::ELF::R_AARCH64_PREL64:
    return true;
  }
  return false;
}

bool AArch64Relocator::isControlFlowRelocation(
    Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_AARCH64_CALL26:
  case llvm::ELF::R_AARCH64_JUMP26:
  case llvm::ELF::R_AARCH64_CONDBR19:
  case llvm::ELF::R_AARCH64_TSTBR14:
    return true;
  }
  return false;
}
