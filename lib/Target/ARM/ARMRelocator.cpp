//===- ARMRelocator.cpp----------------------------------------------------===//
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

#include "ARMRelocator.h"
#include "ARMRelocationFunctions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/MathExtras.h"
#include <array>

// ApplyReloc Mutex.
namespace {
std::mutex m_ApplyRelocMutex;
}

using namespace eld;

//=========================================//
// Relocation helper function              //
//=========================================//
static Relocator::DWord getThumbBit(ARMRelocator &pParent,
                                    Relocation &RelocToApply, bool IsJump) {
  if (!RelocToApply.getSymInfo())
    return 0;
  // Set thumb bit if
  // - symbol has type of STT_FUNC, is defined and with bit 0 of its value set
  //
  // If the relocation is a jump, pretend the target is STT_FUNC even if it
  // isn't marked that way; otherwise, we would just throw away bit 0.
  Relocator::DWord thumbBit =
      ((!RelocToApply.getSymInfo()->isUndef() ||
        RelocToApply.getSymInfo()->isDyn()) &&
       (RelocToApply.getSymInfo()->getType() == ResolveInfo::Function ||
        IsJump) &&
       ((pParent.getSymValue(&RelocToApply) & 0x1) != 0))
          ? 1
          : 0;
  return thumbBit;
}

static uint64_t helper_bit_select(uint64_t pA, uint64_t pB, uint64_t Mask) {
  return (pA & ~Mask) | (pB & Mask);
}

// Strip LSB (THUMB bit) if "S" is a THUMB target.
static inline void helper_clear_thumb_bit(Relocator::Address &RelocValue) {
  RelocValue &= (~0x1);
}

static uint32_t helper_get_rem_for_group(unsigned Group, uint32_t RelocValue) {
  uint32_t Rem;
  do {
    uint32_t LZ = llvm::countl_zero(RelocValue) & ~1;
    Rem = RelocValue;
    if (LZ == 32)
      break;
    RelocValue &= 0xffffff >> LZ;
  } while (Group--);
  return Rem;
}

// Get an relocation entry in .rel.dyn and set its type to pType,
// its FragmentRef to pReloc->targetFrag() and its ResolveInfo to
// pReloc->symInfo()
static Relocation *helper_DynRel_init(ELFObjectFile *Obj, Relocation *R,
                                      ResolveInfo *Symbol, Fragment *F,
                                      uint32_t Offset,
                                      Relocator::Type RelocType,
                                      ARMGNULDBackend &B) {
  Relocation *rel_entry = B.getRelaDyn()->createOneReloc();
  rel_entry->setType(RelocType);
  rel_entry->setTargetRef(make<FragmentRef>(*F, Offset));
  rel_entry->setSymInfo(Symbol);
  if (R)
    rel_entry->setAddend(R->getAddend());

  // This is one insane thing, that we need to do. scanRelocations is called
  // rightly before merge sections, so any strings that are merged need to be
  // updated after merge is done to get the right symbol value. Lets record the
  // fact that we created a relative relocation for a relocation that may be
  // pointing to a merge string.
  if (R && (RelocType == llvm::ELF::R_ARM_RELATIVE ||
            RelocType == llvm::ELF::R_ARM_IRELATIVE)) {
    B.recordRelativeReloc(rel_entry, R);
  }
  return rel_entry;
}

static ARMGOT *CreateGOT(ELFObjectFile *Obj, Relocation &RelocToApply,
                         bool HasRel, ARMGNULDBackend &B, bool isExec) {
  // rsym - The relocation target symbol
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  ARMGOT *G = B.createGOT(GOT::Regular, rsym);

  if (!HasRel) {
    G->setValueType(GOT::SymbolValue);
    return G;
  }

  // A non-default-visibility weak undefined symbol resolves to 0; no dynamic
  // relocation needed.
  if ((rsym->isHidden() || rsym->isProtected()) && rsym->isWeakUndef())
    return G;

  // If the symbol is not preemptible and we are not building an executable,
  // then try to use a relative reloc. We use a relative reloc if the symbol is
  // hidden otherwise.
  bool useRelative =
      (rsym->isHidden() || (!isExec && !B.isSymbolPreemptible(*rsym)));

  helper_DynRel_init(
      Obj, &RelocToApply, rsym, G, 0x0,
      useRelative ? llvm::ELF::R_ARM_RELATIVE : llvm::ELF::R_ARM_GLOB_DAT, B);
  if (useRelative)
    G->setValueType(GOT::SymbolValue);
  return G;
}

static Relocator::DWord
helper_extract_movw_movt_addend(Relocator::DWord Target) {
  // imm16: [19-16][11-0]
  return llvm::SignExtend64((((Target >> 4)) & 0xf000U) | (Target & 0xfffU),
                            16);
}

static Relocator::DWord
helper_insert_val_movw_movt_inst(Relocator::DWord Target,
                                 Relocator::DWord pImm) {
  // imm16: [19-16][11-0]
  Target &= 0xfff0f000U;
  Target |= pImm & 0x0fffU;
  Target |= (pImm & 0xf000U) << 4;
  return Target;
}

static Relocator::DWord
helper_extract_thumb_movw_movt_addend(Relocator::DWord RelocValue) {
  // imm16: [19-16][26][14-12][7-0]
  return llvm::SignExtend64(
      (((RelocValue >> 4) & 0xf000U) | ((RelocValue >> 15) & 0x0800U) |
       ((RelocValue >> 4) & 0x0700U) | (RelocValue & 0x00ffU)),
      16);
}

static Relocator::DWord
helper_insert_val_thumb_movw_movt_inst(Relocator::DWord RelocValue,
                                       Relocator::DWord pImm) {
  // imm16: [19-16][26][14-12][7-0]
  RelocValue &= 0xfbf08f00U;
  RelocValue |= (pImm & 0xf000U) << 4;
  RelocValue |= (pImm & 0x0800U) << 15;
  RelocValue |= (pImm & 0x0700U) << 4;
  RelocValue |= (pImm & 0x00ffU);
  return RelocValue;
}

static Relocator::DWord helper_thumb32_branch_offset(Relocator::DWord Upper16,
                                                     Relocator::DWord Lower16) {
  Relocator::DWord s = (Upper16 & (1U << 10)) >> 10, // 26 bit
      u = Upper16 & 0x3ffU,                          // 25-16
      l = Lower16 & 0x7ffU,                          // 10-0
      j1 = (Lower16 & (1U << 13)) >> 13,             // 13
      j2 = (Lower16 & (1U << 11)) >> 11;             // 11
  Relocator::DWord i1 = j1 ^ s ? 0 : 1, i2 = j2 ^ s ? 0 : 1;

  // [31-25][24][23][22][21-12][11-1][0]
  //      0   s  i1  i2      u     l  0
  return llvm::SignExtend64(
      (s << 24) | (i1 << 23) | (i2 << 22) | (u << 12) | (l << 1), 25);
}

static Relocator::DWord helper_thumb32_branch_upper(Relocator::DWord Upper16,
                                                    Relocator::DWord Offset) {
  uint32_t sign = ((Offset & 0x80000000U) >> 31);
  return (Upper16 & ~0x7ffU) | ((Offset >> 12) & 0x3ffU) | (sign << 10);
}

static Relocator::DWord helper_thumb32_branch_lower(Relocator::DWord Lower16,
                                                    Relocator::DWord Offset) {
  uint32_t sign = ((Offset & 0x80000000U) >> 31);
  return ((Lower16 & ~0x2fffU) | ((((Offset >> 23) & 1) ^ !sign) << 13) |
          ((((Offset >> 22) & 1) ^ !sign) << 11) | ((Offset >> 1) & 0x7ffU));
}

static Relocator::DWord
helper_thumb32_cond_branch_offset(Relocator::DWord Upper16,
                                  Relocator::DWord Lower16) {
  uint32_t s = (Upper16 & 0x0400U) >> 10;
  uint32_t j1 = (Lower16 & 0x2000U) >> 13;
  uint32_t j2 = (Lower16 & 0x0800U) >> 11;
  uint32_t lower = (Lower16 & 0x07ffU);
  uint32_t upper = (s << 8) | (j2 << 7) | (j1 << 6) | (Upper16 & 0x003fU);
  return llvm::SignExtend64((upper << 12) | (lower << 1), 21);
}

static Relocator::DWord
helper_thumb32_cond_branch_upper(Relocator::DWord Upper16,
                                 Relocator::DWord Offset) {
  uint32_t sign = ((Offset & 0x80000000U) >> 31);
  return (Upper16 & 0xfbc0U) | (sign << 10) | ((Offset & 0x0003f000U) >> 12);
}

static Relocator::DWord
helper_thumb32_cond_branch_lower(Relocator::DWord Lower16,
                                 Relocator::DWord Offset) {
  uint32_t j2 = (Offset & 0x00080000U) >> 19;
  uint32_t j1 = (Offset & 0x00040000U) >> 18;
  uint32_t lo = (Offset & 0x00000ffeU) >> 1;
  return (Lower16 & 0xd000U) | (j1 << 13) | (j2 << 11) | lo;
}

ARMGOT *ARMRelocator::getTLSModuleID(ResolveInfo *R, bool isStatic) {
  static ARMGOT *G = nullptr;
  if (G != nullptr) {
    getTarget().recordGOT(R, G);
    return G;
  }

  G = getTarget().createGOT(GOT::TLS_LD, nullptr);

  if (!isStatic)
    helper_DynRel_init(nullptr, nullptr, nullptr, G, 0x0,
                       llvm::ELF::R_ARM_TLS_DTPMOD32, getTarget());

  getTarget().recordGOT(R, G);
  return G;
}

//===--------------------------------------------------------------------===//
// Relocation Functions and Tables
//===--------------------------------------------------------------------===//
DECL_ARM_APPLY_RELOC_FUNCS

/// the prototype of applying function
typedef Relocator::Result (*ApplyFunctionType)(Relocation &RelocToApply,
                                               ARMRelocator &pParent);

// The table entry of applying functions.
struct ApplyFunctionEntry {
  ApplyFunctionEntry() = default;
  ApplyFunctionEntry(ApplyFunctionType pFunc, const char *pName)
      : func(pFunc), name(pName) {}
  ApplyFunctionType func = nullptr;
  const char *name = nullptr;
};

static constexpr size_t ARM_MAXRELOCS = llvm::ELF::R_ARM_TLS_IE32_FDPIC + 1;

static std::array<ApplyFunctionEntry, ARM_MAXRELOCS> createApplyFunctions() {
  std::array<ApplyFunctionEntry, ARM_MAXRELOCS> Functions{};

  // ARM.def is the source of truth for public relocation names and values.
#define ELF_RELOC(Name, Value)                                                 \
  Functions[Value] = ApplyFunctionEntry(&unsupport, #Name);
#include "llvm/BinaryFormat/ELFRelocs/ARM.def"
#undef ELF_RELOC

  // Replace the default handler for relocations implemented by ELD.
#define ADD_ARM_RELOC_OVERRIDE(Type, Func, Name)                               \
  Functions[Type] = ApplyFunctionEntry(&Func, Name);
  DECL_ARM_APPLY_RELOC_FUNC_OVERRIDES(ADD_ARM_RELOC_OVERRIDE)
#undef ADD_ARM_RELOC_OVERRIDE

  return Functions;
}

static const auto ApplyFunctions = createApplyFunctions();

//===--------------------------------------------------------------------===//
// ARMRelocator
//===--------------------------------------------------------------------===//
ARMRelocator::ARMRelocator(ARMGNULDBackend &pParent, LinkerConfig &Config,
                           Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(pParent) {}

bool ARMRelocator::isPICRelocTypeSupported(const Relocation &reloc) const {
  switch (reloc.getType()) {
  case llvm::ELF::R_ARM_ABS16:
  case llvm::ELF::R_ARM_ABS12:
  case llvm::ELF::R_ARM_THM_ABS5:
  case llvm::ELF::R_ARM_ABS8:
  case llvm::ELF::R_ARM_BASE_ABS:
  case llvm::ELF::R_ARM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_MOVT_ABS:
  case llvm::ELF::R_ARM_THM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_THM_MOVT_ABS:
  case llvm::ELF::R_ARM_TLS_LE12:
  case llvm::ELF::R_ARM_TLS_IE12GP:
    return false;
  case llvm::ELF::R_ARM_TLS_LE32:
    return getConfig().getOptions().isPIE();
  default:
    return true;
  }
}

Relocator::Result
ARMRelocator::applyRelocation(Relocation &RelocationToProcess) {
  Relocation::Type type = RelocationToProcess.getType();
  if (type >= ApplyFunctions.size() || !ApplyFunctions[type].func) {
    return Relocator::Unknown;
  }

  ResolveInfo *symInfo = RelocationToProcess.getSymInfo();

  if (symInfo) {
    LDSymbol *outSymbol = symInfo->getOutputSymbol();
    if (outSymbol && outSymbol->hasFragRef()) {
      ELFSection *S =
          outSymbol->getFragRef()->getFragment()->getOwningSection();
      if (S->isDiscard() ||
          (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> relocGuard(RelocationMutex);
        issueUndefRef(RelocationToProcess, *S->getInputFile(), S);
        return Relocator::OK;
      }
    }
  }

  return ApplyFunctions[type].func(RelocationToProcess, *this);
}

const char *ARMRelocator::getName(Relocator::Type RelocType) const {
  return RelocType >= ApplyFunctions.size() || !ApplyFunctions[RelocType].name
             ? "INVALID_RELOC"
             : ApplyFunctions[RelocType].name;
}

uint32_t ARMRelocator::getNumRelocs() const { return ApplyFunctions.size(); }

Relocator::Size ARMRelocator::getSize(Relocation::Type RelocType) const {
  return 32;
}

bool ARMRelocator::isDynamicRelocSupported(const Relocation &reloc) const {
  switch (reloc.getType()) {
  case llvm::ELF::R_ARM_RELATIVE:
  case llvm::ELF::R_ARM_COPY:
  case llvm::ELF::R_ARM_GLOB_DAT:
  case llvm::ELF::R_ARM_JUMP_SLOT:
  case llvm::ELF::R_ARM_ABS32:
  case llvm::ELF::R_ARM_ABS32_NOI:
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_TLS_DTPMOD32:
  case llvm::ELF::R_ARM_TLS_DTPOFF32:
  case llvm::ELF::R_ARM_TLS_TPOFF32:
    return true;
  default:
    return false;
  }
}

void ARMRelocator::scanLocalReloc(InputFile &LinkInput, Relocation::Type Type,
                                  Relocation &RelocToApply,
                                  const ELFSection &RelocSection) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *rsym = RelocToApply.getSymInfo();

  switch (getRelocationScanKind(Type)) {
  case RelocationScanKind::Absolute:
    if (Type == llvm::ELF::R_ARM_ABS32 || Type == llvm::ELF::R_ARM_ABS32_NOI) {
      // If building PIC object (shared library or PIC executable), a dynamic
      // relocation with RELATIVE type to this location is needed.
      if (getConfig().isSharedLibraryOrPIE()) {
        if (!checkDynamicRelocAllowed(RelocToApply, RelocSection, true))
          return;
        helper_DynRel_init(Obj, &RelocToApply, rsym,
                           RelocToApply.getTargetRef()->getFragment(),
                           RelocToApply.getTargetRef()->getOffset(),
                           llvm::ELF::R_ARM_RELATIVE, getTarget());
        rsym->setReserved(rsym->reserved() | ReserveRel);
        getTarget().checkAndSetHasTextRel(RelocSection);
      }
      return;
    }
    // PIC code should not contain these kinds of relocation.
    if (getConfig().isSharedLibraryOrPIE()) {
      getConfig().raise(Diag::non_pic_relocation)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData()
          << RelocToApply.getSourcePath(getConfig().getOptions());
    }
    return;

  case RelocationScanKind::Gotoff:
    // FIXME: A GOT section is needed.
    return;

  case RelocationScanKind::GOT: {
    if (Type != llvm::ELF::R_ARM_GOT_BREL && Type != llvm::ELF::R_ARM_GOT_PREL)
      return;
    // A GOT entry is needed for these relocation type.
    // return if we already create GOT for this symbol
    if (rsym->reserved() & ReserveGOT)
      return;
    CreateGOT(Obj, RelocToApply, false, getTarget(),
              getConfig().isNonPIEExecutable());
    // set GOT bit
    rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::BaseRelative: {
    if (Type != llvm::ELF::R_ARM_BASE_PREL)
      return;
    // FIXME: Currently we only support R_ARM_BASE_PREL against
    // symbol _GLOBAL_OFFSET_TABLE_
    if (rsym != getTarget().getGOTSymbol()->getResolveInfo())
      getConfig().raise(Diag::base_relocation)
          << (int)RelocToApply.getType() << rsym->getNameData();
    return;
  }
  case RelocationScanKind::Dynamic: {
    // These are relocation type for dynamic linker, should not
    // appear in object file.
    getConfig().raise(Diag::dynamic_relocation) << (int)RelocToApply.getType();
    getTarget().getModule().setFailure(true);
    return;
  }

  case RelocationScanKind::TLSGD: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    if (rsym->reserved() & ReserveGOT)
      return;

    // set up a pair of got entries and a pair of dyn rel
    ARMGOT *G = getTarget().createGOT(GOT::TLS_GD, rsym);
    if (getConfig().isStaticLink()) {
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      G->getFirst()->setReservedValue(1);
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      G->getNext()->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    // setup dyn rel for got entries against rsym
    helper_DynRel_init(Obj, &RelocToApply, rsym, G->getFirst(), 0x0,
                       llvm::ELF::R_ARM_TLS_DTPMOD32, getTarget());
    helper_DynRel_init(Obj, &RelocToApply, rsym, G->getNext(), 0x0,
                       llvm::ELF::R_ARM_TLS_DTPOFF32, getTarget());

    // set GOT bit
    rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::TLSLDM: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    ARMGOT *G =
        getTLSModuleID(RelocToApply.getSymInfo(), getConfig().isStaticLink());
    if (getConfig().isStaticLink()) {
      G->getFirst()->setReservedValue(1);
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      return;
    }
    return;
  }

  case RelocationScanKind::TLSIE: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    if (rsym->reserved() & ReserveGOT)
      return;

    // set up the got and the corresponding rel entry
    ARMGOT *G = getTarget().createGOT(GOT::TLS_IE, rsym);
    if (getConfig().isStaticLink() || getConfig().isBuildingExecutable()) {
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    // The symbol-zero REL relocation needs the TLS offset as its GOT addend.
    G->setValueType(GOT::SymbolValue);
    helper_DynRel_init(Obj, &RelocToApply, rsym, G, 0x0,
                       llvm::ELF::R_ARM_TLS_TPOFF32, getTarget());
    getTarget().setHasStaticTLS();
    if (rsym->reserved() == Relocator::None)
      rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::None:
  case RelocationScanKind::Relative:
  case RelocationScanKind::Branch:
  case RelocationScanKind::NormalizeTarget1:
    break;
  }
}

void ARMRelocator::scanGlobalReloc(InputFile &LinkInput, Relocation::Type Type,
                                   Relocation &RelocToApply,
                                   eld::IRBuilder &Builder,
                                   ELFSection &RelocSection,
                                   CopyRelocs &CopyRelocs) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *rsym = RelocToApply.getSymInfo();

  switch (getRelocationScanKind(Type)) {
  case RelocationScanKind::Absolute: {
    bool isSymbolPreemptible = getTarget().isSymbolPreemptible(*rsym);
    // Absolute relocation type, symbol may needs PLT entry or
    // dynamic relocation entry
    if (isSymbolPreemptible && (rsym->getType() == ResolveInfo::Function)) {
      // create plt for this symbol if it does not have one
      if (!(rsym->reserved() & ReservePLT)) {
        // Symbol needs PLT entry, we need to reserve a PLT entry
        // and the corresponding GOT and dynamic relocation entry
        // in .got and .rel.plt.
        getTarget().createPLT(rsym);
        // set PLT bit
        rsym->setReserved(rsym->reserved() | ReservePLT);
      }
    }

    if (getTarget().symbolNeedsDynRel(*rsym, (rsym->reserved() & ReservePLT),
                                      true)) {
      if (getTarget().symbolNeedsCopyReloc(RelocToApply, *rsym)) {
        // check if the option -z nocopyreloc is given
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << rsym->getNameData() << LinkInput.getInput()->decoratedPath()
              << rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        CopyRelocs.insert(rsym);
      } else {
        if (!checkDynamicRelocAllowed(RelocToApply, RelocSection, true))
          return;
        helper_DynRel_init(Obj, &RelocToApply, rsym,
                           RelocToApply.getTargetRef()->getFragment(),
                           RelocToApply.getTargetRef()->getOffset(),
                           isSymbolPreemptible ? llvm::ELF::R_ARM_ABS32
                                               : llvm::ELF::R_ARM_RELATIVE,
                           getTarget());
        rsym->setReserved(rsym->reserved() | ReserveRel);
        getTarget().checkAndSetHasTextRel(RelocSection);
      }
    }
    return;
  }

  case RelocationScanKind::Gotoff: {
    // FIXME: A GOT section is needed
    return;
  }

  case RelocationScanKind::BaseRelative:
    // FIXME: Currently we only support these relocations against
    // symbol _GLOBAL_OFFSET_TABLE_
    if (rsym != getTarget().getGOTSymbol()->getResolveInfo()) {
      getConfig().raise(Diag::base_relocation)
          << (int)RelocToApply.getType() << rsym->getNameData()
          << "ARM/Hexagon Support";
      getTarget().getModule().setFailure(true);
      return;
    }
    LLVM_FALLTHROUGH;
  case RelocationScanKind::Relative: {
    // Relative addressing relocation, may needs dynamic relocation

    if (getTarget().symbolNeedsDynRel(*rsym, (rsym->reserved() & ReservePLT),
                                      false)) {
      // symbol needs dynamic relocation entry, reserve an entry in .rel.dyn
      if (getTarget().symbolNeedsCopyReloc(RelocToApply, *rsym)) {
        CopyRelocs.insert(rsym);
      } else {
        if (!checkDynamicRelocAllowed(RelocToApply, RelocSection, false))
          return;
        rsym->setReserved(rsym->reserved() | ReserveRel);
        getTarget().checkAndSetHasTextRel(RelocSection);
      }
    }
    return;
  }

  case RelocationScanKind::Branch: {
    // These are branch relocation (except PREL31)
    // A PLT entry is needed when building shared library

    // return if we already create plt for this symbol
    if (rsym->reserved() & ReservePLT)
      return;

    // if symbol is defined in the output file and it's not
    // preemptible, no need plt
    if (!getTarget().isSymbolPreemptible(*rsym))
      return;
    // Hidden symbol will not go into dynsym
    if (rsym->getVisibility() == ResolveInfo::Hidden)
      return;

    // Symbol needs PLT entry, we need to reserve a PLT entry
    // and the corresponding GOT and dynamic relocation entry
    // in .got and .rel.plt.
    getTarget().createPLT(rsym);
    // set PLT bit
    rsym->setReserved(rsym->reserved() | ReservePLT);
    return;
  }

  case RelocationScanKind::GOT: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (rsym->reserved() & ReserveGOT)
      return;
    // if the symbol cannot be fully resolved at link time, then we need a
    // dynamic relocation
    CreateGOT(Obj, RelocToApply, !getConfig().isStaticLink(), getTarget(),
              getConfig().isNonPIEExecutable());
    // set GOT bit
    rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::Dynamic: {
    // These are relocation type for dynamic linker, should not
    // appear in object file.
    getConfig().raise(Diag::dynamic_relocation) << (int)RelocToApply.getType();
    getTarget().getModule().setFailure(true);
    return;
  }

  case RelocationScanKind::TLSGD: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    if (rsym->reserved() & ReserveGOT)
      return;

    // set up a pair of got entries and a pair of dyn rel
    ARMGOT *G = getTarget().createGOT(GOT::TLS_GD, rsym);

    if (getConfig().isStaticLink()) {
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      G->getFirst()->setReservedValue(1);
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      G->getNext()->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    // setup dyn rel for got entries against rsym
    helper_DynRel_init(Obj, &RelocToApply, rsym, G->getFirst(), 0x0,
                       llvm::ELF::R_ARM_TLS_DTPMOD32, getTarget());
    helper_DynRel_init(Obj, &RelocToApply, rsym, G->getNext(), 0x0,
                       llvm::ELF::R_ARM_TLS_DTPOFF32, getTarget());

    // set GOT bit
    rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  } break;

  case RelocationScanKind::TLSLDM: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    ARMGOT *G =
        getTLSModuleID(RelocToApply.getSymInfo(), getConfig().isStaticLink());
    if (getConfig().isStaticLink()) {
      G->getFirst()->setReservedValue(1);
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      return;
    }
    return;
  }

  case RelocationScanKind::TLSIE: {
    if (rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToApply.getType()
          << RelocToApply.getSymInfo()->getNameData();
    if (rsym->reserved() & ReserveGOT)
      return;

    // set up the got and the corresponding rel entry
    ARMGOT *G = getTarget().createGOT(GOT::TLS_IE, rsym);
    if (getConfig().isStaticLink() ||
        (getConfig().isBuildingExecutable() &&
         !getTarget().isSymbolPreemptible(*rsym))) {
      rsym->setReserved(rsym->reserved() | ReserveGOT);
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    helper_DynRel_init(Obj, &RelocToApply, rsym, G, 0x0,
                       llvm::ELF::R_ARM_TLS_TPOFF32, getTarget());
    getTarget().setHasStaticTLS();
    rsym->setReserved(rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::None:
  case RelocationScanKind::NormalizeTarget1:
    break;
  }
}

bool ARMRelocator::isControlFlowRelocation(Relocation::Type relocType) const {
  switch (relocType) {
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_CALL:
  case llvm::ELF::R_ARM_JUMP24:
  case llvm::ELF::R_ARM_PLT32:
  case llvm::ELF::R_ARM_THM_CALL:
  case llvm::ELF::R_ARM_THM_JUMP24:
  case llvm::ELF::R_ARM_THM_JUMP19:
  case llvm::ELF::R_ARM_THM_JUMP11:
  case llvm::ELF::R_ARM_THM_JUMP8:
  case llvm::ELF::R_ARM_THM_JUMP6:
    return true;
  }
  return false;
}

bool ARMRelocator::isAbsDataRelocation(Relocation::Type relocType) const {
  switch (relocType) {
  case llvm::ELF::R_ARM_ABS8:
  case llvm::ELF::R_ARM_ABS16:
  case llvm::ELF::R_ARM_ABS32:
  case llvm::ELF::R_ARM_ABS32_NOI:
  case llvm::ELF::R_ARM_TARGET1:
    return true;
  }
  return false;
}

bool ARMRelocator::isAbsOrPCRELAddressInstrRelocation(
    Relocation::Type relocType) const {
  switch (relocType) {
  case llvm::ELF::R_ARM_REL32:
  case llvm::ELF::R_ARM_PREL31:
  case llvm::ELF::R_ARM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_MOVT_ABS:
  case llvm::ELF::R_ARM_MOVW_PREL_NC:
  case llvm::ELF::R_ARM_MOVT_PREL:
  case llvm::ELF::R_ARM_THM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_THM_MOVT_ABS:
  case llvm::ELF::R_ARM_THM_MOVW_PREL_NC:
  case llvm::ELF::R_ARM_THM_MOVT_PREL:
    return true;
  }
  return false;
}

bool ARMRelocator::isRegularGOTInstrRelocation(
    Relocation::Type relocType) const {
  switch (relocType) {
  case llvm::ELF::R_ARM_GOT_BREL:
  case llvm::ELF::R_ARM_GOT_ABS:
  case llvm::ELF::R_ARM_GOT_PREL:
    return true;
  }
  return false;
}

bool ARMRelocator::isUnsupportedIFuncRelocation(
    Relocation::Type relocType) const {
  switch (relocType) {
  case llvm::ELF::R_ARM_THM_JUMP19:
  case llvm::ELF::R_ARM_THM_JUMP11:
  case llvm::ELF::R_ARM_THM_JUMP8:
    return true;
  }
  return false;
}

void ARMRelocator::handleScanForNonPreemptibleIFunc(Relocation &R,
                                                    ELFObjectFile *Obj) {
  ResolveInfo *RI = R.getSymInfo();
  Relocation::Type RType = R.getType();

  bool isValidRelocForIFunc = isControlFlowRelocation(RType) ||
                              isAbsDataRelocation(RType) ||
                              isAbsOrPCRELAddressInstrRelocation(RType) ||
                              isRegularGOTInstrRelocation(RType);
  if (!isValidRelocForIFunc)
    getConfig().raise(Diag::warn_invalid_reloc_for_ifunc)
        << getName(RType)
        << RI->getDecoratedName(getConfig().getOptions().shouldDemangle());

  if (isUnsupportedIFuncRelocation(RType))
    getConfig().raise(Diag::warn_unsupported_reloc_for_ifunc)
        << getName(RType)
        << RI->getDecoratedName(getConfig().getOptions().shouldDemangle());

  if (isRegularGOTInstrRelocation(RType))
    RI->setIFuncNeedsGOT();
  if (isAbsDataRelocation(RType) || isAbsOrPCRELAddressInstrRelocation(RType))
    RI->setIFuncDirectRef();

  if (RI->reserved() & ReservePLT)
    return;
  getTarget().createPLT(RI, /*isIRelative=*/true);
  RI->setReserved(RI->reserved() | ReservePLT);
}

bool ARMRelocator::needsSerialScan(const Relocation &Reloc,
                                   const ELFSection &) const {
  ResolveInfo *Sym = Reloc.getSymInfo();
  if (Sym->isIFunc() && getConfig().isStaticLink())
    return true;

  const Relocation::Type Type = Reloc.getType();
  const RelocationScanKind Kind = getRelocationScanKind(Type);
  if (Kind == RelocationScanKind::NormalizeTarget1)
    return true;

  const bool IsLocal = Sym->isLocal();
  const bool IsPreemptible = !IsLocal && getTarget().isSymbolPreemptible(*Sym);
  switch (Kind) {
  case RelocationScanKind::Absolute:
    return getConfig().isSharedLibraryOrPIE() || IsPreemptible;
  case RelocationScanKind::BaseRelative:
    if (IsLocal)
      return Type == llvm::ELF::R_ARM_BASE_PREL &&
             Sym != getTarget().getGOTSymbol()->getResolveInfo();
    if (Sym != getTarget().getGOTSymbol()->getResolveInfo())
      return true;
    return getConfig().isSharedLibraryOrPIE() || IsPreemptible;
  case RelocationScanKind::Relative:
    return !IsLocal && (getConfig().isSharedLibraryOrPIE() || IsPreemptible);
  case RelocationScanKind::Branch:
    return !IsLocal && IsPreemptible &&
           Sym->getVisibility() != ResolveInfo::Hidden;
  case RelocationScanKind::GOT:
    return !IsLocal || Type != llvm::ELF::R_ARM_GOT_ABS;
  case RelocationScanKind::Dynamic:
  case RelocationScanKind::TLSGD:
  case RelocationScanKind::TLSLDM:
  case RelocationScanKind::TLSIE:
    return true;
  case RelocationScanKind::None:
  case RelocationScanKind::Gotoff:
  case RelocationScanKind::NormalizeTarget1:
    return false;
  }
}

ARMRelocator::RelocationScanKind
ARMRelocator::getRelocationScanKind(Relocation::Type Type) const {
  if (Type == llvm::ELF::R_ARM_TARGET1)
    return RelocationScanKind::NormalizeTarget1;
  if (Type == llvm::ELF::R_ARM_TARGET2) {
    switch (getConfig().getOptions().getTarget2Policy()) {
    case GeneralOptions::Target2Policy::Abs:
      Type = llvm::ELF::R_ARM_ABS32;
      break;
    case GeneralOptions::Target2Policy::Rel:
      Type = llvm::ELF::R_ARM_REL32;
      break;
    case GeneralOptions::Target2Policy::GotRel:
      Type = llvm::ELF::R_ARM_GOT_PREL;
      break;
    }
  }

  switch (Type) {
  case llvm::ELF::R_ARM_ABS32:
  case llvm::ELF::R_ARM_ABS32_NOI:
  case llvm::ELF::R_ARM_ABS16:
  case llvm::ELF::R_ARM_ABS12:
  case llvm::ELF::R_ARM_THM_ABS5:
  case llvm::ELF::R_ARM_ABS8:
  case llvm::ELF::R_ARM_BASE_ABS:
  case llvm::ELF::R_ARM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_MOVT_ABS:
  case llvm::ELF::R_ARM_THM_MOVW_ABS_NC:
  case llvm::ELF::R_ARM_THM_MOVT_ABS:
    return RelocationScanKind::Absolute;
  case llvm::ELF::R_ARM_GOTOFF32:
  case llvm::ELF::R_ARM_GOTOFF12:
    return RelocationScanKind::Gotoff;
  case llvm::ELF::R_ARM_BASE_PREL:
  case llvm::ELF::R_ARM_THM_MOVW_BREL_NC:
  case llvm::ELF::R_ARM_THM_MOVW_BREL:
  case llvm::ELF::R_ARM_THM_MOVT_BREL:
    return RelocationScanKind::BaseRelative;
  case llvm::ELF::R_ARM_REL32:
  case llvm::ELF::R_ARM_LDR_PC_G0:
  case llvm::ELF::R_ARM_SBREL32:
  case llvm::ELF::R_ARM_THM_PC8:
  case llvm::ELF::R_ARM_MOVW_PREL_NC:
  case llvm::ELF::R_ARM_MOVT_PREL:
  case llvm::ELF::R_ARM_THM_MOVW_PREL_NC:
  case llvm::ELF::R_ARM_THM_MOVT_PREL:
  case llvm::ELF::R_ARM_THM_ALU_PREL_11_0:
  case llvm::ELF::R_ARM_THM_PC12:
  case llvm::ELF::R_ARM_REL32_NOI:
  case llvm::ELF::R_ARM_ALU_PC_G0_NC:
  case llvm::ELF::R_ARM_ALU_PC_G0:
  case llvm::ELF::R_ARM_ALU_PC_G1_NC:
  case llvm::ELF::R_ARM_ALU_PC_G1:
  case llvm::ELF::R_ARM_ALU_PC_G2:
  case llvm::ELF::R_ARM_LDR_PC_G1:
  case llvm::ELF::R_ARM_LDR_PC_G2:
  case llvm::ELF::R_ARM_LDRS_PC_G0:
  case llvm::ELF::R_ARM_LDRS_PC_G1:
  case llvm::ELF::R_ARM_LDRS_PC_G2:
  case llvm::ELF::R_ARM_LDC_PC_G0:
  case llvm::ELF::R_ARM_LDC_PC_G1:
  case llvm::ELF::R_ARM_LDC_PC_G2:
  case llvm::ELF::R_ARM_ALU_SB_G0_NC:
  case llvm::ELF::R_ARM_ALU_SB_G0:
  case llvm::ELF::R_ARM_ALU_SB_G1_NC:
  case llvm::ELF::R_ARM_ALU_SB_G1:
  case llvm::ELF::R_ARM_ALU_SB_G2:
  case llvm::ELF::R_ARM_LDR_SB_G0:
  case llvm::ELF::R_ARM_LDR_SB_G1:
  case llvm::ELF::R_ARM_LDR_SB_G2:
  case llvm::ELF::R_ARM_LDRS_SB_G0:
  case llvm::ELF::R_ARM_LDRS_SB_G1:
  case llvm::ELF::R_ARM_LDRS_SB_G2:
  case llvm::ELF::R_ARM_LDC_SB_G0:
  case llvm::ELF::R_ARM_LDC_SB_G1:
  case llvm::ELF::R_ARM_LDC_SB_G2:
  case llvm::ELF::R_ARM_MOVW_BREL_NC:
  case llvm::ELF::R_ARM_MOVT_BREL:
  case llvm::ELF::R_ARM_MOVW_BREL:
    return RelocationScanKind::Relative;
  case llvm::ELF::R_ARM_PC24:
  case llvm::ELF::R_ARM_THM_CALL:
  case llvm::ELF::R_ARM_PLT32:
  case llvm::ELF::R_ARM_CALL:
  case llvm::ELF::R_ARM_JUMP24:
  case llvm::ELF::R_ARM_THM_JUMP24:
  case llvm::ELF::R_ARM_SBREL31:
  case llvm::ELF::R_ARM_PREL31:
  case llvm::ELF::R_ARM_THM_JUMP19:
  case llvm::ELF::R_ARM_THM_JUMP6:
  case llvm::ELF::R_ARM_THM_JUMP11:
  case llvm::ELF::R_ARM_THM_JUMP8:
    return RelocationScanKind::Branch;
  case llvm::ELF::R_ARM_GOT_BREL:
  case llvm::ELF::R_ARM_GOT_ABS:
  case llvm::ELF::R_ARM_GOT_PREL:
    return RelocationScanKind::GOT;
  case llvm::ELF::R_ARM_COPY:
  case llvm::ELF::R_ARM_GLOB_DAT:
  case llvm::ELF::R_ARM_JUMP_SLOT:
  case llvm::ELF::R_ARM_RELATIVE:
    return RelocationScanKind::Dynamic;
  case llvm::ELF::R_ARM_TLS_GD32:
    return RelocationScanKind::TLSGD;
  case llvm::ELF::R_ARM_TLS_LDM32:
    return RelocationScanKind::TLSLDM;
  case llvm::ELF::R_ARM_TLS_IE32:
    return RelocationScanKind::TLSIE;
  default:
    return RelocationScanKind::None;
  }
}

void ARMRelocator::scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                                          ELFSection &Section,
                                          CopyRelocs &CopyRelocSet) {
  ResolveInfo *Sym = Reloc.getSymInfo();

  if (Reloc.getType() == llvm::ELF::R_ARM_TARGET1)
    Reloc.setType(llvm::ELF::R_ARM_ABS32);

  Relocation::Type Type = Reloc.getType();

  // Set R_ARM_TARGET2 to R_ARM_ABS32/R_ARM_REL32/R_ARM_GOT_PREL.
  if (Type == llvm::ELF::R_ARM_TARGET2) {
    switch (getConfig().getOptions().getTarget2Policy()) {
    case GeneralOptions::Target2Policy::Abs:
      Type = llvm::ELF::R_ARM_ABS32;
      break;
    case GeneralOptions::Target2Policy::Rel:
      Type = llvm::ELF::R_ARM_REL32;
      break;
    case GeneralOptions::Target2Policy::GotRel:
      Type = llvm::ELF::R_ARM_GOT_PREL;
      break;
    }
  }

  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&Input);

  // A reference to a non-preemptible IFunc in a static link is resolved
  // through an IRELATIVE PLT entry regardless of whether the symbol is local
  // or global.
  if (Sym->isIFunc() && getConfig().isStaticLink())
    return handleScanForNonPreemptibleIFunc(Reloc, Obj);

  if (Sym->isLocal())
    scanLocalReloc(Input, Type, Reloc, Section);
  else
    scanGlobalReloc(Input, Type, Reloc, *getModule().getIRBuilder(), Section,
                    CopyRelocSet);
}

//=========================================//
// Each relocation function implementation //
//=========================================//

// R_ARM_NONE
Relocator::Result none(Relocation &RelocToApply, ARMRelocator &pParent) {
  return Relocator::OK;
}

static Relocator::Result ldr_pc_group(Relocation &RelocToApply,
                                      ARMRelocator &pParent, unsigned Group) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  if (getThumbBit(pParent, RelocToApply, /*IsJump*/ false))
    helper_clear_thumb_bit(S);

  // Extract the signed addend encoded by the LDR literal immediate.
  // Bit 23 is the U bit: set means +imm12, clear means -imm12.
  Relocator::DWord I = RelocToApply.getTarget();
  Relocator::DWord U = 0x00800000;
  Relocator::DWord A = (I & U) ? (I & 0xfff) : -static_cast<int64_t>(I & 0xfff);
  A += RelocToApply.getAddend();

  // Compute the PC-relative displacement, then choose the output U bit from
  // its sign while encoding the absolute magnitude.
  Relocator::DWord X = S + A - P;
  if (static_cast<int64_t>(X) < 0) {
    U = 0x0;
    X = -static_cast<int64_t>(X);
  }

  // R_ARM_LDR_PC_Gn encodes the group residual in the imm12 field.
  uint32_t Imm = helper_get_rem_for_group(Group, X);
  if (!llvm::isUInt<12>(Imm))
    return reportUnsignedOverflow(RelocToApply, pParent, Imm, 12);

  // Preserve the instruction opcode/register fields and replace only U+imm12.
  RelocToApply.getTarget() = (I & 0xff7ff000) | U | Imm;
  return Relocator::OK;
}

// R_ARM_LDR_PC_G0: S + A - P
Relocator::Result ldr_pc_g0(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldr_pc_group(RelocToApply, pParent, 0);
}

// R_ARM_LDR_PC_G1: S + A - P
Relocator::Result ldr_pc_g1(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldr_pc_group(RelocToApply, pParent, 1);
}

// R_ARM_LDR_PC_G2: S + A - P
Relocator::Result ldr_pc_g2(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldr_pc_group(RelocToApply, pParent, 2);
}

Relocator::Result thm_pc8(Relocation &RelocToApply, ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  // Pa = (PC + 4) & ~3 per ARM ABI for Thumb PC8 relocation
  Relocator::Address Pa = (P + 4) & ~3;
  Relocator::DWord A = RelocToApply.getAddend();
  if (getThumbBit(pParent, RelocToApply, /*IsJump*/ false))
    helper_clear_thumb_bit(S);
  int64_t val = (int64_t)(S + A) - (int64_t)Pa;
  if (val < 0 || val > 0x3ff) {
    RelocToApply.issueUnsignedOverflow(pParent, pParent.getConfig(), val, 0,
                                       0x3ff);
    return ARMRelocator::Overflow;
  }
  if (val & 0x3)
    return ARMRelocator::BadReloc;
  RelocToApply.getTarget() =
      (RelocToApply.getTarget() & 0xff00) | ((val & 0x3fc) >> 2);
  return Relocator::OK;
}

Relocator::Result thm_pc12(Relocation &RelocToApply, ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::Address Pa = P & ~3;

  // 32-bit Thumb instruction stored as two 16-bit halfwords.
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);

  // LDR (literal) T2:
  // U bit is bit[7] of the upper halfword.
  // imm12 is bits[11:0] of the lower halfword.
  bool u = upper_inst & 0x0080;
  uint32_t imm12 = lower_inst & 0x0fff;

  // Extract the implicit signed addend from the instruction.
  int64_t A = u ? static_cast<int64_t>(imm12) : -static_cast<int64_t>(imm12);
  A += RelocToApply.getAddend();

  // Thumb state bit.
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);

  // R_ARM_THM_PC12:
  // X = ((S + A) | T) - Pa
  int64_t val = static_cast<int64_t>((S + A) | T) - static_cast<int64_t>(Pa);

  // Match LLD: ignore Thumb bit after forming the displacement.
  if (T)
    val &= ~0x1;

  uint16_t u_bit = 0x0080;
  if (val < 0) {
    val = -val;
    u_bit = 0;
  }

  // imm12 must fit in 12 bits.
  if (val > 0xfff) {
    RelocToApply.issueUnsignedOverflow(pParent, pParent.getConfig(), val, 0,
                                       0xfff);
    return ARMRelocator::Overflow;
  }

  // Encode U and imm12 back into the Thumb-32 instruction.
  upper_inst = (upper_inst & 0xff7f) | u_bit;
  lower_inst = (lower_inst & 0xf000) | static_cast<uint16_t>(val);

  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = upper_inst;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) = lower_inst;

  return Relocator::OK;
}

// R_ARM_ABS32: (S + A) | T
Relocator::Result abs32(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord A = RelocToApply.getTarget() + RelocToApply.getAddend();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // If the flag of target section is not ALLOC, we will not scan this
  // relocation
  // but perform static relocation. (e.g., applying .debug section)
  if (!RelocToApply.getTargetRef()->getOutputELFSection()->isAlloc()) {
    RelocToApply.getTarget() = (S + A) | T;
    return Relocator::OK;
  }

  if (rsym && (rsym->reserved() & Relocator::ReserveRel) &&
      (pParent.getTarget().isSymbolPreemptible(*rsym)))
    return Relocator::OK;

  if (rsym && rsym->reserved() & Relocator::ReservePLT) {
    S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(DiagEngine);
    T = 0;
  }

  if (rsym && rsym->isWeakUndef() && pParent.getConfig().isNonPIEExecutable())
    S = 0;

  // perform static relocation
  RelocToApply.getTarget() = (S + A) | T;
  return Relocator::OK;
}

static Relocator::Result getSBRelBase(Relocation &RelocToApply,
                                      ARMRelocator &pParent,
                                      Relocator::Address &Base) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();

  std::lock_guard<std::mutex> relocGuard(m_ApplyRelocMutex);
  ELFSegment *SBRelSeg = pParent.getSBRELSegment();
  ELFSegment *RSeg = nullptr;

  // If the symbol is not associated with any fragment, the symbol
  // may be a linker script symbol. Figure out where the linker
  // script symbol belongs to.
  if (!RelocToApply.getSymInfo()
           ->getOutputSymbol()
           ->getFragRef()
           ->getFragment()) {
    ELFSection *SInfo = pParent.getTarget().getSectionInfo(
        RelocToApply.getSymInfo()->getOutputSymbol());
    if (!SInfo || !SInfo->getOutputSection()) {
      DiagEngine->raise(Diag::sbrel_reloc_no_section)
          << RelocToApply.getSymInfo()->getNameData();
      return Relocator::BadReloc;
    }
    RSeg = SInfo->getOutputSection()->getLoadSegment();
  } else {
    RSeg = RelocToApply.getTargetSegment();
  }

  if (!SBRelSeg) {
    SBRelSeg = RSeg;
    pParent.setSBRELSegment(RSeg);
  }

  if (RSeg && RSeg != SBRelSeg) {
    DiagEngine->raise(Diag::sbrel_reloc_different_seg)
        << RelocToApply.getSymInfo()->getNameData()
        << RelocToApply.getSourcePath(pParent.getConfig().getOptions());
    return Relocator::BadReloc;
  }

  Base = RSeg->getVaddr();
  return Relocator::OK;
}

// R_ARM_REL32: ((S + A) | T) - P
// R_ARM_SBREL32: ((S + A) | T) - B(S)
Relocator::Result rel32(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  // perform static relocation
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord A = RelocToApply.getTarget() + RelocToApply.getAddend();
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());

  // An external symbol may need PLT (this reloc is from a stub/veneer)
  if (!RelocToApply.getSymInfo()->isLocal()) {
    if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT) {
      S = pParent.getTarget()
              .findEntryInPLT(RelocToApply.getSymInfo())
              ->getAddr(DiagEngine);
      T = 0; // PLT is not thumb.
    }
  }

  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // perform relocation
  if (RelocToApply.getType() == llvm::ELF::R_ARM_SBREL32) {
    Relocator::Result Result = getSBRelBase(RelocToApply, pParent, P);
    if (Result != Relocator::OK)
      return Result;
  }

  RelocToApply.getTarget() = ((S + A) | T) - P;
  return Relocator::OK;
}

// R_ARM_BASE_PREL: B(S) + A - P
Relocator::Result base_prel(Relocation &RelocToApply, ARMRelocator &pParent) {
  // perform static relocation
  Relocator::DWord A = RelocToApply.getTarget() + RelocToApply.getAddend();
  RelocToApply.getTarget() =
      pParent.getSymValue(&RelocToApply) + A -
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  return Relocator::OK;
}

// R_ARM_GOTOFF32: ((S + A) | T) - GOT_ORG
Relocator::Result gotoff32(Relocation &RelocToApply, ARMRelocator &pParent) {
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord A = RelocToApply.getTarget() + RelocToApply.getAddend();
  Relocator::Address GOT_ORG = pParent.getTarget().getGOTSymbolAddr();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  RelocToApply.getTarget() = ((S + A) | T) - GOT_ORG;
  return Relocator::OK;
}

// R_ARM_GOT_BREL: GOT(S) + A - GOT_ORG
Relocator::Result got_brel(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc = rsym->isIFunc() && pParent.getConfig().isStaticLink();
  // For a static-context ifunc, the GOT reference resolves to its dedicated
  // GOT slot when one exists (direct reference present, for pointer equality);
  // otherwise it falls back to the GOTPLT slot of PLT[ifunc].
  if ((!isStaticIFunc && !(rsym->reserved() & Relocator::ReserveGOT)) ||
      (isStaticIFunc && !(rsym->reserved() & Relocator::ReservePLT)))
    return Relocator::BadReloc;

  GOT *G = pParent.getTarget().findEntryInGOT(rsym);
  if (!G) {
    ASSERT(isStaticIFunc,
           "Non-ifunc symbols reaching here must always have a GOT entry!");
    ARMPLT *P = pParent.getTarget().findEntryInPLT(rsym);
    G = P->getGOT();
  }
  Relocator::Address GOT_S = G->getAddr(DiagEngine);

  Relocator::DWord A = RelocToApply.getTarget() + RelocToApply.getAddend();
  Relocator::Address GOT_ORG = pParent.getTarget().getGOTSymbolAddr();
  // Apply relocation.
  RelocToApply.getTarget() = GOT_S + A - GOT_ORG;

  return Relocator::OK;
}

// R_ARM_GOT_PREL: GOT(S) + A - P
Relocator::Result got_prel(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc = rsym->isIFunc() && pParent.getConfig().isStaticLink();
  if ((!isStaticIFunc && !(rsym->reserved() & Relocator::ReserveGOT)) ||
      (isStaticIFunc && !(rsym->reserved() & Relocator::ReservePLT))) {
    return Relocator::BadReloc;
  }
  GOT *G = pParent.getTarget().findEntryInGOT(rsym);
  if (!G) {
    ASSERT(isStaticIFunc,
           "Non-ifunc symbols reaching here must always have a GOT entry!");
    ARMPLT *P = pParent.getTarget().findEntryInPLT(rsym);
    G = P->getGOT();
  }
  Relocator::Address GOT_S = G->getAddr(DiagEngine);

  Relocator::DWord A = RelocToApply.getAddend() + RelocToApply.getTarget();
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());

  // Apply relocation.
  RelocToApply.getTarget() = GOT_S + A - P;

  return Relocator::OK;
}

// R_ARM_THM_JUMP8: S + A - P
Relocator::Result thm_jump8(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::DWord A =
      llvm::SignExtend64((RelocToApply.getTarget() & 0x00ff) << 1, 8) +
      RelocToApply.getAddend();
  // S depends on PLT exists or not
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT)
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);

  Relocator::DWord X = S + A - P;
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<9>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 9);
  //                    Make sure the Imm is 0.          Result Mask.
  RelocToApply.getTarget() =
      (RelocToApply.getTarget() & 0xFFFFFF00u) | ((X & 0x01FEu) >> 1);
  return Relocator::OK;
}

// R_ARM_THM_JUMP11: S + A - P
Relocator::Result thm_jump11(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::DWord A =
      llvm::SignExtend64((RelocToApply.getTarget() & 0x07ff) << 1, 11) +
      RelocToApply.getAddend();
  // S depends on PLT exists or not
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT)
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);

  Relocator::DWord X = S + A - P;
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<12>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 12);
  //                    Make sure the Imm is 0.          Result Mask.
  RelocToApply.getTarget() =
      (RelocToApply.getTarget() & 0xFFFFF800u) | ((X & 0x0FFEu) >> 1);
  return Relocator::OK;
}

// R_ARM_THM_JUMP19: ((S + A) | T) - P
Relocator::Result thm_jump19(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);

  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ true);
  Relocator::DWord A =
      helper_thumb32_cond_branch_offset(upper_inst, lower_inst);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::Address S;
  // if symbol has plt
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT) {
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);
    T = 0; // PLT is not thumb.
  } else {
    S = pParent.getSymValue(&RelocToApply);
    if (T != 0x0)
      helper_clear_thumb_bit(S);
  }

  if (0x0 == T) {
    // FIXME: conditional branch to PLT in THUMB-2 not supported yet
    DiagEngine->raise(Diag::unsupport_cond_branch_reloc)
        << (int)RelocToApply.getType();
    return Relocator::BadReloc;
  }

  Relocator::DWord X = ((S + A) | T) - P;
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<21>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 21);

  upper_inst = helper_thumb32_cond_branch_upper(upper_inst, X);
  lower_inst = helper_thumb32_cond_branch_lower(lower_inst, X);

  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = upper_inst;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) = lower_inst;

  return Relocator::OK;
}

// R_ARM_LDRS_PC_Gn: S + A - P
static Relocator::Result ldrs_pc_group(Relocation &RelocToApply,
                                       ARMRelocator &pParent, unsigned Group) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);

  uint32_t I = RelocToApply.getTarget();

  // LDRD/LDRH/LDRSB/LDRSH literal: U is bit 23 and the immediate is
  // split as imm4H:imm4L.
  bool U = I & 0x00800000;
  uint32_t imm8 = ((I & 0x00000f00) >> 4) | (I & 0xf);

  // Recover the implicit signed addend.
  int64_t A = U ? static_cast<int64_t>(imm8) : -static_cast<int64_t>(imm8);
  A += RelocToApply.getAddend();

  // Match LLD: form the PC-relative displacement before ignoring the
  // Thumb bit for function symbols.
  int64_t X = ((static_cast<int64_t>(S) + A) | static_cast<int64_t>(T)) -
              static_cast<int64_t>(P);

  if (T)
    X &= ~int64_t{1};

  uint32_t UBit = 0x00800000;
  uint64_t Magnitude = X;
  if (X < 0) {
    UBit = 0;
    Magnitude = static_cast<uint64_t>(-X);
  }

  // Select the residual for the requested group.
  uint32_t Imm =
      helper_get_rem_for_group(Group, static_cast<uint32_t>(Magnitude));

  // LDRS group relocations encode an 8-bit magnitude in imm4H:imm4L.
  if (!llvm::isUInt<8>(Imm))
    return reportUnsignedOverflow(RelocToApply, pParent, Imm, 8);

  I = (I & 0xff7ff0f0) | UBit | ((Imm & 0xf0) << 4) | (Imm & 0xf);

  RelocToApply.getTarget() = I;
  return Relocator::OK;
}

// R_ARM_LDRS_PC_G0: S + A - P
Relocator::Result ldrs_pc_g0(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldrs_pc_group(RelocToApply, pParent, /*pGroup=*/0);
}

// R_ARM_LDRS_PC_G1: S + A - P
Relocator::Result ldrs_pc_g1(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldrs_pc_group(RelocToApply, pParent, /*pGroup=*/1);
}

// R_ARM_LDRS_PC_G2: S + A - P
Relocator::Result ldrs_pc_g2(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldrs_pc_group(RelocToApply, pParent, /*pGroup=*/2);
}

static Relocator::Result ldc_group(Relocation &RelocToApply,
                                   ARMRelocator &pParent, unsigned Group,
                                   Relocator::Address Base) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);

  if (getThumbBit(pParent, RelocToApply, /*IsJump*/ false))
    helper_clear_thumb_bit(S);

  uint32_t I = RelocToApply.getTarget();

  // LDC/STC encodes an 8-bit immediate scaled by four.
  int64_t A = static_cast<int64_t>((I & 0xff) << 2);
  if (!(I & 0x00800000))
    A = -A;

  A += RelocToApply.getAddend();

  int64_t X = static_cast<int64_t>(S) + A - static_cast<int64_t>(Base);

  uint32_t UBit = 0x00800000;
  uint64_t Magnitude = static_cast<uint64_t>(X);
  if (X < 0) {
    UBit = 0;
    Magnitude = static_cast<uint64_t>(-X);
  }

  uint32_t Residual =
      helper_get_rem_for_group(Group, static_cast<uint32_t>(Magnitude));

  if (Residual >= 0x400) {
    RelocToApply.issueUnsignedOverflow(pParent, pParent.getConfig(), Residual,
                                       0, 0x3ff);
    return Relocator::Overflow;
  }

  if (Residual & 0x3)
    return Relocator::BadReloc;

  I = (I & 0xff7fff00) | UBit | (Residual >> 2);

  RelocToApply.getTarget() = I;
  return Relocator::OK;
}

// R_ARM_LDC_PC_G0: S + A - P
Relocator::Result ldc_pc_g0(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldc_group(
      RelocToApply, pParent, /*pGroup=*/0,
      RelocToApply.place(pParent.getModule(), pParent.getConfig()));
}

// R_ARM_LDC_PC_G1: S + A - P
Relocator::Result ldc_pc_g1(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldc_group(
      RelocToApply, pParent, /*pGroup=*/1,
      RelocToApply.place(pParent.getModule(), pParent.getConfig()));
}

// R_ARM_LDC_SB_G0: S + A - B(S)
Relocator::Result ldc_sb_g0(Relocation &RelocToApply, ARMRelocator &pParent) {
  Relocator::Address B;
  Relocator::Result Result = getSBRelBase(RelocToApply, pParent, B);
  if (Result != Relocator::OK)
    return Result;

  return ldc_group(RelocToApply, pParent, /*pGroup=*/0, B);
}

// R_ARM_LDC_PC_G2: S + A - P
Relocator::Result ldc_pc_g2(Relocation &RelocToApply, ARMRelocator &pParent) {
  return ldc_group(
      RelocToApply, pParent, /*pGroup=*/2,
      RelocToApply.place(pParent.getModule(), pParent.getConfig()));
}

// R_ARM_ALU_PC_Gn / R_ARM_ALU_PC_Gn_NC: ((S + A) | T) - P
// Shared worker for the whole ALU_PC group family. pGroup selects which
// group's residual to encode and pCheck selects whether encoding failure is
// reported (false for the _NC variants, which silently truncate instead).
static Relocator::Result alu_pc_group(Relocation &RelocToApply,
                                      ARMRelocator &pParent, unsigned Group,
                                      bool Check) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());

  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // 5.6.1.1 If the instruction is a SUB, or an LDR/STR type instruction with
  // the ‘up’ bit clear, then the initial addend is formed by negating the
  // unsigned immediate value encoded in the instruction.
  uint32_t I = RelocToApply.getTarget();
  uint32_t A = llvm::rotr<uint32_t>(I & 0xff, ((I & 0xf00) >> 8) * 2);
  if (I & 0x00400000)
    A = -A;

  I &= 0xff3ff000;

  // Choose instruction type (ADD or SUB) and compute the absolute value.
  uint32_t X = ((S + A) | T) - P;
  uint32_t Imm = X;
  if ((int32_t)X >= 0)
    I |= 0x00800000; // ADD
  else {
    I |= 0x00400000; // SUB
    X = -X;
    Imm = -Imm;
  }

  // R_ARM_ALU_PC_Gn encodes the group residual as a modified immediate
  // (4-bit even rotate + 8-bit constant).
  uint32_t Rem = helper_get_rem_for_group(Group, X);
  unsigned LZ = llvm::countl_zero(Rem) & ~1u;
  uint32_t RotImm = Rem;
  uint32_t Rot = 0;
  if (LZ < 24) {
    RotImm = llvm::rotr<uint32_t>(Rem, 24 - LZ);
    Rot = (LZ + 8) << 7;
  }

  if (Check && RotImm > 0xff) {
    RelocToApply.issueUnencodableImmediate(pParent, pParent.getConfig(), Imm);
    return Relocator::BadImm;
  }

  RelocToApply.getTarget() = I | Rot | (RotImm & 0xff);

  return Relocator::OK;
}

Relocator::Result alu_pc_g0(Relocation &RelocToApply, ARMRelocator &pParent) {
  return alu_pc_group(RelocToApply, pParent, /*pGroup=*/0, /*pCheck=*/true);
}

Relocator::Result alu_pc_g0_nc(Relocation &RelocToApply,
                               ARMRelocator &pParent) {
  return alu_pc_group(RelocToApply, pParent, /*pGroup=*/0, /*pCheck=*/false);
}

Relocator::Result alu_pc_g1(Relocation &RelocToApply, ARMRelocator &pParent) {
  return alu_pc_group(RelocToApply, pParent, /*pGroup=*/1, /*pCheck=*/true);
}

Relocator::Result alu_pc_g1_nc(Relocation &RelocToApply,
                               ARMRelocator &pParent) {
  return alu_pc_group(RelocToApply, pParent, /*pGroup=*/1, /*pCheck=*/false);
}

Relocator::Result alu_pc_g2(Relocation &RelocToApply, ARMRelocator &pParent) {
  return alu_pc_group(RelocToApply, pParent, /*pGroup=*/2, /*pCheck=*/true);
}

// R_ARM_PC24: ((S + A) | T) - P
// R_ARM_PLT32: ((S + A) | T) - P
// R_ARM_JUMP24: ((S + A) | T) - P
// R_ARM_CALL: ((S + A) | T) - P
Relocator::Result call(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  // If target is undefined weak symbol, we only need to jump to the
  // next instruction unless it has PLT entry. Rewrite instruction
  // to NOP.
  if (RelocToApply.getSymInfo()->isWeak() &&
      RelocToApply.getSymInfo()->isUndef() &&
      !RelocToApply.getSymInfo()->isDyn() &&
      !(RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT)) {
    // change target to NOP : mov r0, r0
    RelocToApply.getTarget() =
        (RelocToApply.getTarget() & 0xf0000000U) | 0x01a00000;
    return Relocator::OK;
  }

  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ true);
  Relocator::DWord A =
      llvm::SignExtend64((RelocToApply.getTarget() & 0x00FFFFFFu) << 2, 26) +
      RelocToApply.getAddend();
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // S depends on PLT exists or not
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT) {
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);
    T = 0; // PLT is not thumb.
  }

  // At this moment (after relaxation), if the jump target is thumb instruction,
  // switch mode is needed, rewrite the instruction to BLX
  if (T != 0 && pParent.getTarget().canRewriteToBLX()) {
    // cannot rewrite to blx for R_ARM_JUMP24
    if (RelocToApply.getType() == llvm::ELF::R_ARM_JUMP24)
      return Relocator::BadReloc;
    if (RelocToApply.getType() == llvm::ELF::R_ARM_PC24)
      return Relocator::BadReloc;

    RelocToApply.getTarget() = (RelocToApply.getTarget() & 0xffffff) |
                               0xfa000000 | (((S + A - P) & 2) << 23);
  }

  Relocator::DWord X = ((S + A) | T) - P;
  // Check X is 24bit sign int. If not, we should use stub or PLT before apply.
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<26>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 26);
  //                    Make sure the Imm is 0.          Result Mask.
  RelocToApply.getTarget() =
      (RelocToApply.getTarget() & 0xFF000000u) | ((X & 0x03FFFFFEu) >> 2);

  // if Target is ARM, we need to rewrite BLX to BL.
  if (T == 0 && (RelocToApply.getTarget() >> 25) == 0x7D)
    RelocToApply.getTarget() =
        (RelocToApply.getTarget() & 0x00FFFFFFu) | (0xEB << 24);

  return Relocator::OK;
}

// R_ARM_THM_CALL: ((S + A) | T) - P
// R_ARM_THM_JUMP24: ((S + A) | T) - P
Relocator::Result thm_call(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  // If target is undefined weak symbol, we only need to jump to the
  // next instruction unless it has PLT entry. Rewrite instruction
  // to NOP.
  if (RelocToApply.getSymInfo()->isWeak() &&
      RelocToApply.getSymInfo()->isUndef() &&
      !RelocToApply.getSymInfo()->isDyn() &&
      !(RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT)) {
    RelocToApply.getTarget() = (0xbf00U << 16) | 0xe000U;
    return Relocator::OK;
  }

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);

  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ true);
  Relocator::DWord A = helper_thumb32_branch_offset(upper_inst, lower_inst);
  Relocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::Address S;

  // if symbol has plt
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT) {
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);
    T = 0; // PLT is not thumb.
  } else {
    S = pParent.getSymValue(&RelocToApply);
    if (T != 0x0)
      helper_clear_thumb_bit(S);
  }

  S = S + A;

  // At this moment (after relaxation), if the jump target is arm
  // instruction, switch mode is needed, rewrite the instruction to BLX
  if (T == 0 && pParent.getTarget().canRewriteToBLX()) {
    if (RelocToApply.getType() != llvm::ELF::R_ARM_THM_JUMP24) {
      // for BLX, select bit 1 from relocation base address to jump target
      // address
      S = helper_bit_select(S, P, 0x2);
      // rewrite instruction to BLX
      lower_inst &= ~0x1000U;
    }
  } else {
    // otherwise, the instruction should be BL
    lower_inst |= 0x1000U;
  }

  Relocator::DWord X = (S | T) - P;

  // FIXME: Check bit size is 24(thumb2) or 22?
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<25>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 25);

  upper_inst = helper_thumb32_branch_upper(upper_inst, X);
  lower_inst = helper_thumb32_branch_lower(lower_inst, X);

  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = upper_inst;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) = lower_inst;

  return Relocator::OK;
}

// R_ARM_MOVW_ABS_NC: (S + A) | T
Relocator::Result movw_abs_nc(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord A =
      helper_extract_movw_movt_addend(RelocToApply.getTarget()) +
      RelocToApply.getAddend();
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  ELFSection *target_sect = RelocToApply.getTargetRef()->getOutputELFSection();

  // If the flag of target section is not ALLOC, we will not scan this
  // relocation but perform static relocation. (e.g., applying .debug section)
  if (target_sect->isAlloc()) {
    // use plt
    if (rsym->reserved() & Relocator::ReservePLT) {
      S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(DiagEngine);
      T = 0; // PLT is not thumb
    }
  }

  // perform static relocation
  Relocator::DWord X = (S + A) | T;
  RelocToApply.getTarget() = helper_insert_val_movw_movt_inst(
      RelocToApply.getTarget() + RelocToApply.getAddend(), X);
  return Relocator::OK;
}

// R_ARM_MOVW_PREL_NC: ((S + A) | T) - P
Relocator::Result movw_prel_nc(Relocation &RelocToApply,
                               ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::DWord A =
      helper_extract_movw_movt_addend(RelocToApply.getTarget()) +
      RelocToApply.getAddend();
  if (T != 0x0)
    helper_clear_thumb_bit(S);
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc =
      (rsym && rsym->isIFunc() && pParent.getConfig().isStaticLink());
  if (isStaticIFunc) {
    DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
    S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(DiagEngine);
    T = 0;
  }
  Relocator::DWord X = ((S + A) | T) - P;
  RelocToApply.getTarget() =
      helper_insert_val_movw_movt_inst(RelocToApply.getTarget(), X);
  return Relocator::OK;
}

// R_ARM_MOVT_ABS: S + A
Relocator::Result movt_abs(Relocation &RelocToApply, ARMRelocator &pParent) {
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord A =
      helper_extract_movw_movt_addend(RelocToApply.getTarget()) +
      RelocToApply.getAddend();

  ELFSection *target_sect = RelocToApply.getTargetRef()->getOutputELFSection();

  // If the flag of target section is not ALLOC, we will not scan this
  // relocation
  // but perform static relocation. (e.g., applying .debug section)
  if (target_sect->isAlloc()) {
    // use plt
    if (rsym->reserved() & Relocator::ReservePLT) {
      S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(
          pParent.getConfig().getDiagEngine());
    }
  }

  Relocator::DWord X = S + A;
  X >>= 16;
  // perform static relocation
  RelocToApply.getTarget() =
      helper_insert_val_movw_movt_inst(RelocToApply.getTarget(), X);
  return Relocator::OK;
}

// R_ARM_MOVT_PREL: S + A - P
Relocator::Result movt_prel(Relocation &RelocToApply, ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::DWord A =
      helper_extract_movw_movt_addend(RelocToApply.getTarget()) +
      RelocToApply.getAddend();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc =
      (rsym && rsym->isIFunc() && pParent.getConfig().isStaticLink());
  if (isStaticIFunc)
    S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(
        pParent.getConfig().getDiagEngine());
  Relocator::DWord X = S + A - P;
  X >>= 16;

  RelocToApply.getTarget() =
      helper_insert_val_movw_movt_inst(RelocToApply.getTarget(), X);
  return Relocator::OK;
}

// R_ARM_THM_MOVW_ABS_NC: (S + A) | T
Relocator::Result thm_movw_abs_nc(Relocation &RelocToApply,
                                  ARMRelocator &pParent) {
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);
  Relocator::DWord val = ((upper_inst) << 16) | (lower_inst);
  Relocator::DWord A =
      helper_extract_thumb_movw_movt_addend(val) + RelocToApply.getAddend();

  ELFSection *target_sect = RelocToApply.getTargetRef()->getOutputELFSection();
  // If the flag of target section is not ALLOC, we will not scan this
  // relocation
  // but perform static relocation. (e.g., applying .debug section)
  if (target_sect->isAlloc()) {
    // use plt
    if (rsym->reserved() & Relocator::ReservePLT) {
      S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(
          pParent.getConfig().getDiagEngine());
      T = 0; // PLT is not thumb
    }
  }
  Relocator::DWord X = (S + A) | T;

  val = helper_insert_val_thumb_movw_movt_inst(val, X);
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = val >> 16;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) =
      val & 0xFFFFu;

  return Relocator::OK;
}

// R_ARM_THM_MOVW_PREL_NC: ((S + A) | T) - P
Relocator::Result thm_movw_prel_nc(Relocation &RelocToApply,
                                   ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);
  Relocator::DWord val = ((upper_inst) << 16) | (lower_inst);
  Relocator::DWord A =
      helper_extract_thumb_movw_movt_addend(val) + RelocToApply.getAddend();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc =
      (rsym && rsym->isIFunc() && pParent.getConfig().isStaticLink());
  if (isStaticIFunc) {
    DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
    S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(DiagEngine);
    T = 0;
  }
  Relocator::DWord X = ((S + A) | T) - P;

  val = helper_insert_val_thumb_movw_movt_inst(val, X);
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = val >> 16;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) =
      val & 0xFFFFu;

  return Relocator::OK;
}

// R_ARM_THM_MOVW_BREL_NC: ((S + A) | T) - B(S)
// R_ARM_THM_MOVW_BREL: ((S + A) | T) - B(S)
Relocator::Result thm_movw_brel(Relocation &RelocToApply,
                                ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  ;
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);
  Relocator::DWord val = ((upper_inst) << 16) | (lower_inst);
  Relocator::DWord A =
      helper_extract_thumb_movw_movt_addend(val) + RelocToApply.getAddend();

  Relocator::DWord X = ((S + A) | T) - P;

  val = helper_insert_val_thumb_movw_movt_inst(val, X);
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = val >> 16;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) =
      val & 0xFFFFu;

  return Relocator::OK;
}

// R_ARM_THM_MOVT_ABS: S + A
Relocator::Result thm_movt_abs(Relocation &RelocToApply,
                               ARMRelocator &pParent) {
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  Relocator::Address S = pParent.getSymValue(&RelocToApply);

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);
  Relocator::DWord val = ((upper_inst) << 16) | (lower_inst);
  Relocator::DWord A =
      helper_extract_thumb_movw_movt_addend(val) + RelocToApply.getAddend();

  ELFSection *target_sect = RelocToApply.getTargetRef()->getOutputELFSection();
  // If the flag of target section is not ALLOC, we will not scan this
  // relocation but perform static relocation. (e.g., applying .debug section)
  if (target_sect->isAlloc()) {
    // use plt
    if (rsym->reserved() & Relocator::ReservePLT) {
      S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(
          pParent.getConfig().getDiagEngine());
    }
  }

  Relocator::DWord X = S + A;
  X >>= 16;

  val = helper_insert_val_thumb_movw_movt_inst(val, X);
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = val >> 16;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) =
      val & 0xFFFFu;
  return Relocator::OK;
}

// R_ARM_THM_MOVT_PREL: S + A - P
// R_ARM_THM_MOVT_BREL: S + A - B(S)
Relocator::Result thm_movt_prel(Relocation &RelocToApply,
                                ARMRelocator &pParent) {
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());

  // get lower and upper 16 bit instructions from relocation targetData
  uint16_t upper_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()));
  uint16_t lower_inst =
      *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1);
  Relocator::DWord val = ((upper_inst) << 16) | (lower_inst);
  Relocator::DWord A =
      helper_extract_thumb_movw_movt_addend(val) + RelocToApply.getAddend();
  ResolveInfo *rsym = RelocToApply.getSymInfo();
  bool isStaticIFunc =
      (rsym && rsym->isIFunc() && pParent.getConfig().isStaticLink());
  if (isStaticIFunc)
    S = pParent.getTarget().findEntryInPLT(rsym)->getAddr(
        pParent.getConfig().getDiagEngine());
  Relocator::DWord X = S + A - P;
  X >>= 16;

  val = helper_insert_val_thumb_movw_movt_inst(val, X);
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget())) = val >> 16;
  *(reinterpret_cast<uint16_t *>(&RelocToApply.getTarget()) + 1) =
      val & 0xFFFFu;

  return Relocator::OK;
}

Relocator::Result target2(Relocation &R, ARMRelocator &Parent) {
  switch (Parent.getConfig().getOptions().getTarget2Policy()) {
  case GeneralOptions::Target2Policy::Abs:
    return abs32(R, Parent);
  case GeneralOptions::Target2Policy::Rel:
    return rel32(R, Parent);
  case GeneralOptions::Target2Policy::GotRel:
    return got_prel(R, Parent);
  }
  llvm_unreachable("Unexpected Target2Policy!");
}

// R_ARM_PREL31: ((S + A) | T) - P
Relocator::Result prel31(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  Relocator::DWord target = RelocToApply.getTarget();
  Relocator::DWord T = getThumbBit(pParent, RelocToApply, /*IsJump*/ false);
  Relocator::DWord A =
      llvm::SignExtend64(target, 31) + RelocToApply.getAddend();
  Relocator::DWord P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  if (T != 0x0)
    helper_clear_thumb_bit(S);

  // if symbol has plt
  if (RelocToApply.getSymInfo()->reserved() & Relocator::ReservePLT) {
    S = pParent.getTarget()
            .findEntryInPLT(RelocToApply.getSymInfo())
            ->getAddr(DiagEngine);
    T = 0; // PLT is not thumb.
  }

  Relocator::DWord X = ((S + A) | T) - P;
  RelocToApply.getTarget() = helper_bit_select(target, X, 0x7fffffffU);
  int32_t SignedValue = static_cast<int32_t>(X);
  if (!llvm::isInt<31>(SignedValue))
    return checkSignedRange(RelocToApply, pParent, SignedValue, 31);
  return Relocator::OK;
}

// R_ARM_TLS_GD32: GOT(S) + A - P
// R_ARM_TLS_LDM32: GOT(S) + A - P
// R_ARM_TLS_IE32: GOT(S) + A - P
Relocator::Result tls(Relocation &RelocToApply, ARMRelocator &pParent) {
  DiagnosticEngine *DiagEngine = pParent.getConfig().getDiagEngine();
  ARMGOT *entry = pParent.getTarget().findEntryInGOT(RelocToApply.getSymInfo());
  ARMRelocator::Address GOT_S = entry->getAddr(DiagEngine);
  Relocator::DWord A = RelocToApply.getAddend();
  ARMRelocator::Address P =
      RelocToApply.place(pParent.getModule(), pParent.getConfig());

  // Apply relocation.
  RelocToApply.getTarget() += GOT_S + A - P;
  return Relocator::OK;
}

// R_ARM_TLS_LDO32: S + A - TLS
Relocator::Result tls_ldo32(Relocation &RelocToApply, ARMRelocator &pParent) {
  RelocToApply.getTarget() +=
      pParent.getSymValue(&RelocToApply) + RelocToApply.getAddend();
  return Relocator::OK;
}

// R_ARM_TLS_LE32: S + A + 2 * WordSize +
Relocator::Result tls_le32(Relocation &RelocToApply, ARMRelocator &pParent) {
  const auto &OptTLSBlockVarOffset = pParent.getStaticTLSBlockVarOffset();
  if (!OptTLSBlockVarOffset.has_value()) {
    pParent.getConfig().raise(Diag::no_pt_tls_segment);
    return Relocator::Result::BadReloc;
  }
  RelocToApply.getTarget() += pParent.getSymValue(&RelocToApply) +
                              RelocToApply.getAddend() +
                              OptTLSBlockVarOffset.value();
  return Relocator::OK;
}

Relocator::Result unsupport(Relocation &RelocToApply, ARMRelocator &pParent) {
  return Relocator::Unsupport;
}

// R_ARM_ADD_PREL_20_8 : (S + A - P) >> 20 & 0xFF
Relocator::Result relocAddPREL1(Relocation &RelocToApply,
                                ARMRelocator &pParent) {
  // perform static relocation
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord A = RelocToApply.getAddend();
  Relocator::DWord X =
      (S + A) - RelocToApply.place(pParent.getModule(), pParent.getConfig());
  RelocToApply.getTarget() = RelocToApply.getTarget() | ((X >> 20) & 0xff);
  return Relocator::OK;
}

// R_ARM_ADD_PREL_12_8
Relocator::Result relocAddPREL2(Relocation &RelocToApply,
                                ARMRelocator &pParent) {
  // perform static relocation
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord A = RelocToApply.getAddend();
  Relocator::DWord X =
      (S + A) - RelocToApply.place(pParent.getModule(), pParent.getConfig());
  RelocToApply.getTarget() = RelocToApply.getTarget() | ((X >> 12) & 0xff);
  return Relocator::OK;
}

// R_ARM_LDR_PREL_12
Relocator::Result relocLDR12(Relocation &RelocToApply, ARMRelocator &pParent) {
  // perform static relocation
  Relocator::Address S = pParent.getSymValue(&RelocToApply);
  Relocator::DWord A = RelocToApply.getAddend();
  Relocator::DWord X =
      (S + A) - RelocToApply.place(pParent.getModule(), pParent.getConfig());
  RelocToApply.getTarget() = RelocToApply.getTarget() | (X & 0xfff);
  return Relocator::OK;
}

void ARMRelocator::computeTLSOffsets() {
  const uint32_t WordSize = 0x4;
  auto OptFirstTLSSegVirtualAddr = getFirstTLSSegmentVirtualAddr();
  auto OptMaxTLSSegAlignment = getMaxTLSSegmentAlign();
  if (!OptFirstTLSSegVirtualAddr || !OptMaxTLSSegAlignment)
    return;
  auto FirstTLSSegVirtualAddr = OptFirstTLSSegVirtualAddr.value();
  auto MaxTLSSegAlignment = OptMaxTLSSegAlignment.value();
  StaticTLSBlockVarOffset = 2 * WordSize;
  *StaticTLSBlockVarOffset +=
      ((FirstTLSSegVirtualAddr - 2 * WordSize) & (MaxTLSSegAlignment - 1));
}
