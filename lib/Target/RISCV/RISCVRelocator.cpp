//===- RISCVRelocator.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "RISCVRelocator.h"
#include "RISCVLDBackend.h"
#include "RISCVLLVMExtern.h"
#include "RISCVPLT.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/Resolver.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {

namespace {

struct RelocationDescription;

typedef Relocator::Result (*ApplyFunctionType)(
    eld::Relocation &RelocToProcess, eld::RISCVLDBackend &,
    RISCVRelocator &Parent, RelocationDescription &RelocDesc);

struct RelocationDescription {
  // The application function for the relocation.
  const ApplyFunctionType Func;
  // The Relocation type, this is just kept for convenience when writing new
  // handlers for relocations.
  const Relocator::Type Type;
  // If the user specified, the relocation to be force verified, the relocation
  // is verified for alignment, truncation errors(only for relocations that take
  // in non signed values, signed values are bound to exceed the number of
  // bits).
  bool ForceVerify;
};

#define DECL_RISCV_APPLY_RELOC_FUNC(Name)                                      \
  RISCVRelocator::Result Name(Relocation &Entry, RISCVLDBackend &,             \
                              RISCVRelocator &Parent,                          \
                              RelocationDescription &RelocDesc);

DECL_RISCV_APPLY_RELOC_FUNC(unsupported)
DECL_RISCV_APPLY_RELOC_FUNC(applyNone)
DECL_RISCV_APPLY_RELOC_FUNC(applyAbs)
DECL_RISCV_APPLY_RELOC_FUNC(applyAdditive)
DECL_RISCV_APPLY_RELOC_FUNC(applyRel)
DECL_RISCV_APPLY_RELOC_FUNC(applyRelLO)
DECL_RISCV_APPLY_RELOC_FUNC(applyJumpOrCall)
DECL_RISCV_APPLY_RELOC_FUNC(applyAlign)
DECL_RISCV_APPLY_RELOC_FUNC(applyGPRel)
DECL_RISCV_APPLY_RELOC_FUNC(applyCompressedLUI)
DECL_RISCV_APPLY_RELOC_FUNC(applyCompressedLI)
DECL_RISCV_APPLY_RELOC_FUNC(applyTprelAdd)
DECL_RISCV_APPLY_RELOC_FUNC(applyGOT)
DECL_RISCV_APPLY_RELOC_FUNC(applyXqciloAbs)
DECL_RISCV_APPLY_RELOC_FUNC(applyXqciloGPRel)
DECL_RISCV_APPLY_RELOC_FUNC(applyVendor)

#undef DECL_RISCV_APPLY_RELOC_FUNC

typedef std::unordered_map<Relocator::Type, RelocationDescription>
    RelocationDescMap;

#define PUBLIC_RELOC_DESC_ENTRY(type, fptr)                                    \
  {                                                                            \
    llvm::ELF::type, {                                                         \
      /*func=*/fptr, /*type=*/llvm::ELF::type, /*forceVerify=*/false           \
    }                                                                          \
  }

#define INTERNAL_RELOC_DESC_ENTRY(type, fptr)                                  \
  {                                                                            \
    eld::ELF::riscv::internal::type, {                                         \
      /*func=*/fptr, /*type=*/eld::ELF::riscv::internal::type,                 \
          /*forceVerify=*/false                                                \
    }                                                                          \
  }

/* Not const: the `forceVerify` entries might be changed. */
RelocationDescMap RelocDescs = {
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_NONE, applyNone),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_32, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_64, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_RELATIVE, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_COPY, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_JUMP_SLOT, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_DTPMOD32, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_DTPMOD64, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_DTPREL32, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_DTPREL64, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_TPREL32, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_TPREL64, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_BRANCH, applyJumpOrCall),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_JAL, applyJumpOrCall),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CALL, applyJumpOrCall),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CALL_PLT, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_GOT_HI20, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_GOT_HI20, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLS_GD_HI20, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_PCREL_HI20, applyRel),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_PCREL_LO12_I, applyRelLO),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_PCREL_LO12_S, applyRelLO),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_HI20, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_LO12_I, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_LO12_S, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TPREL_HI20, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TPREL_LO12_I, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TPREL_LO12_S, applyAbs),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TPREL_ADD, applyTprelAdd),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_ADD8, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_ADD16, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_ADD32, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_ADD64, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB8, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB16, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB32, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB64, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_GOT32_PCREL, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_ALIGN, applyAlign),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_RVC_BRANCH, applyJumpOrCall),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_RVC_JUMP, applyJumpOrCall),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_RELAX, applyNone),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB6, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SET6, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SET8, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SET16, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SET32, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_32_PCREL, applyRel),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SET_ULEB128, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_SUB_ULEB128, applyAdditive),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLSDESC_HI20, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLSDESC_LOAD_LO12, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLSDESC_ADD_LO12, applyGOT),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_TLSDESC_CALL, applyNone),

    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_VENDOR, applyVendor),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM192, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM193, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM194, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM195, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM196, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM197, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM198, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM199, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM200, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM201, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM202, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM203, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM204, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM205, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM206, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM207, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM208, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM209, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM210, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM211, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM212, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM213, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM214, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM215, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM216, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM217, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM218, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM219, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM220, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM221, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM222, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM223, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM224, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM225, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM226, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM227, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM228, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM229, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM230, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM231, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM232, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM233, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM234, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM235, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM236, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM237, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM238, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM239, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM240, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM241, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM242, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM243, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM244, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM245, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM246, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM247, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM248, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM249, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM250, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM251, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM252, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM253, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM254, unsupported),
    PUBLIC_RELOC_DESC_ENTRY(R_RISCV_CUSTOM255, unsupported),

    /* Internal Relocations for Relaxation */
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_RVC_LUI, applyCompressedLUI),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_RVC_LI, applyCompressedLI),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_GPREL_I, applyGPRel),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_GPREL_S, applyGPRel),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_TPREL_I, unsupported),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_TPREL_S, unsupported),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_TBJAL, applyNone),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_ABS26_I, applyXqciloAbs),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_ABS26_S, applyXqciloAbs),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_GPREL26_I, applyXqciloGPRel),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_GPREL26_S, applyXqciloGPRel),

    /* Vendor Relocations: QUALCOMM */
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_ABS20_U, applyAbs),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_E_BRANCH, applyJumpOrCall),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_E_32, applyAbs),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_E_CALL_PLT, applyJumpOrCall),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_ACCESS_16, applyNone),
    INTERNAL_RELOC_DESC_ENTRY(R_RISCV_QC_ACCESS_32, applyNone),
};

#undef INTERNAL_RELOC_DESC_ENTRY
#undef PUBLIC_RELOC_DESC_ENTRY

} // anonymous namespace

//===--------------------------------------------------------------------===//
// RISCVRelocator
//===--------------------------------------------------------------------===//
RISCVRelocator::RISCVRelocator(RISCVLDBackend &Backend, LinkerConfig &Config,
                               Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(Backend) {
  // Mark force verify bit for specified relcoations
  if (getModule().getPrinter()->verifyReloc() &&
      getConfig().getOptions().getVerifyRelocList().size()) {
    auto &list = getConfig().getOptions().getVerifyRelocList();
    for (auto &[i, desc] : RelocDescs) {
      const auto RelocName = getRISCVRelocName(desc.Type);
      if (list.find(RelocName) != list.end())
        desc.ForceVerify = true;
    }
  }
}

namespace {

/// helper_Rela_init - Get an relocation entry in .rela.dyn
Relocation *helper_DynRel_init(ELFObjectFile *Obj, Relocation *R,
                               ResolveInfo *Symbol, Fragment *F,
                               uint32_t Offset, Relocator::Type RelocationType,
                               RISCVLDBackend &B) {
  Relocation *RelaEntry = nullptr;

  RelaEntry = B.getRelaDyn()->createOneReloc();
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
  if (R && (RelocationType == llvm::ELF::R_RISCV_RELATIVE ||
            RelocationType == llvm::ELF::R_RISCV_IRELATIVE)) {
    B.recordRelativeReloc(RelaEntry, R);
  }
  return RelaEntry;
}

RISCVGOT &CreateGOT(ELFObjectFile *Obj, Relocation &RelocToProcess, bool HasRel,
                    RISCVLDBackend &B, bool IsExec) {
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();
  RISCVGOT *G = B.createGOT(GOT::Regular, Rsym);

  if (!HasRel) {
    if (!Rsym->isWeakUndef())
      G->setValueType(GOT::SymbolValue);
    return *G;
  }
  uint8_t Reloc = llvm::ELF::R_RISCV_32;
  if (!B.getConfig().getTargetOptions().is32Bits())
    Reloc = llvm::ELF::R_RISCV_64;

  // A non-default-visibility weak undefined symbol resolves to 0; no dynamic
  // relocation needed.
  if ((Rsym->isHidden() || Rsym->isProtected()) && Rsym->isWeakUndef())
    return *G;

  // If the symbol is not preemptible and we are not building an executable,
  // then try to use a relative reloc. We use a relative reloc if the symbol is
  // hidden otherwise.
  bool UseRelative =
      (Rsym->isHidden() || (!IsExec && !B.isSymbolPreemptible(*Rsym)));
  helper_DynRel_init(Obj, &RelocToProcess, Rsym, G, 0x0,
                     UseRelative ? llvm::ELF::R_RISCV_RELATIVE : Reloc, B);
  if (UseRelative) {
    G->setValueType(GOT::SymbolValue);
  }
  return *G;
}

} // namespace

Relocator::Result
RISCVRelocator::applyRelocation(Relocation &RelocationToProcess) {

  auto ApplyOne = [&](Relocation &RelocationToProcess,
                      bool &HasError) -> Relocator::Result {
    Relocation::Type type = RelocationToProcess.getType();
    ResolveInfo *SymInfo = RelocationToProcess.getSymInfo();

    if (RelocDescs.count(type) == 0) {
      HasError = true;
      return Relocator::Unknown;
    }

    if (SymInfo) {
      LDSymbol *OutSymbol = SymInfo->getOutputSymbol();
      if (OutSymbol && OutSymbol->hasFragRef()) {
        ELFSection *S =
            OutSymbol->getFragRef()->getFragment()->getOwningSection();
        if (S->isDiscard() ||
            (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
          std::lock_guard<std::mutex> RelocGuard(TargetRelocationMutex);
          issueUndefRef(RelocationToProcess, *S->getInputFile(), S);
          HasError = true;
          return Relocator::OK;
        }
      }
    }
    return Relocator::OK;
  };

  bool err = false;

  // apply the relocation
  auto result = ApplyOne(RelocationToProcess, err);
  if (err)
    return result;

  if (RelocationToProcess.getType() == llvm::ELF::R_RISCV_CALL ||
      RelocationToProcess.getType() == llvm::ELF::R_RISCV_CALL_PLT) {
    getTarget().translatePseudoRelocation(&RelocationToProcess);
  }

  auto Desc = RelocDescs.find(RelocationToProcess.getType());
  if (Desc == RelocDescs.end())
    return RISCVRelocator::Unsupport;

  return Desc->second.Func(RelocationToProcess,
                           static_cast<RISCVLDBackend &>(getTarget()), *this,
                           Desc->second);
}

const char *RISCVRelocator::getName(Relocation::Type RelocationType) const {
  return getRISCVReloc(RelocationType).Name;
}

RISCVLDBackend &RISCVRelocator::getTarget() { return TargetBackend; }

const RISCVLDBackend &RISCVRelocator::getTarget() const {
  return TargetBackend;
}

RISCVGOT *RISCVRelocator::getTLSModuleID(ResolveInfo *R, bool IsStatic) {
  static RISCVGOT *G = nullptr;
  if (G != nullptr) {
    getTarget().recordGOT(R, G);
    return G;
  }
  G = getTarget().createGOT(GOT::TLS_LD, nullptr);
  getTarget().recordGOT(R, G);
  return G;
}

bool RISCVRelocator::isRelocSupported(const Relocation &Reloc) const {
  return RelocDescs.count(Reloc.getType()) != 0;
}

// Check if relocation type is legal in code-independent links.
bool RISCVRelocator::isPICRelocTypeSupported(const Relocation &Reloc) const {
  switch (Reloc.getType()) {
  case llvm::ELF::R_RISCV_HI20:
  case llvm::ELF::R_RISCV_LO12_I:
  case llvm::ELF::R_RISCV_LO12_S:
    return false;
  case llvm::ELF::R_RISCV_TPREL_HI20:
  case llvm::ELF::R_RISCV_TPREL_LO12_I:
  case llvm::ELF::R_RISCV_TPREL_LO12_S:
    return getConfig().getOptions().isPIE();
  case llvm::ELF::R_RISCV_SET_ULEB128:
  case llvm::ELF::R_RISCV_SUB_ULEB128:
    return !getTarget().isSymbolPreemptible(*Reloc.getSymInfo());
  default:
    return true;
  }
}

bool RISCVRelocator::needsSerialScan(const Relocation &Reloc,
                                     const ELFSection &) const {
  ResolveInfo *Sym = Reloc.getSymInfo();
  const Relocation::Type Type = Reloc.getType();
  const RelocationScanKind Kind = getRelocationScanKind(Type);

  if (Kind == RelocationScanKind::TLSDESC) {
    if (Type == llvm::ELF::R_RISCV_TLSDESC_ADD_LO12)
      return true;
    return !getConfig().isBuildingExecutable() ||
           getTarget().isSymbolPreemptible(*Sym);
  }

  if (!Sym->isLocal() && Sym->isIFunc() && getConfig().isStaticLink())
    return true;

  switch (Kind) {
  case RelocationScanKind::Address:
    if (Sym->isLocal())
      return (Type == llvm::ELF::R_RISCV_32 || Type == llvm::ELF::R_RISCV_64) &&
             getConfig().isSharedLibraryOrPIE();
    return getConfig().isSharedLibraryOrPIE() ||
           getTarget().isSymbolPreemptible(*Sym);
  case RelocationScanKind::GOT:
  case RelocationScanKind::TLSGD:
  case RelocationScanKind::TLSGOT:
    return true;
  case RelocationScanKind::Calls:
    return !Sym->isLocal() && !getConfig().isStaticLink() &&
           getTarget().isSymbolPreemptible(*Sym);
  case RelocationScanKind::None:
  case RelocationScanKind::TLSDESC:
    return false;
  }
}

RISCVRelocator::RelocationScanKind
RISCVRelocator::getRelocationScanKind(Relocation::Type Type) const {
  switch (Type) {
  case llvm::ELF::R_RISCV_32:
  case llvm::ELF::R_RISCV_64:
  case llvm::ELF::R_RISCV_HI20:
  case llvm::ELF::R_RISCV_LO12_I:
  case llvm::ELF::R_RISCV_LO12_S:
  case eld::ELF::riscv::internal::R_RISCV_QC_E_32:
    return RelocationScanKind::Address;
  case llvm::ELF::R_RISCV_GOT_HI20:
    return RelocationScanKind::GOT;
  case llvm::ELF::R_RISCV_TLS_GD_HI20:
    return RelocationScanKind::TLSGD;
  case llvm::ELF::R_RISCV_TLS_GOT_HI20:
    return RelocationScanKind::TLSGOT;
  case llvm::ELF::R_RISCV_CALL:
  case llvm::ELF::R_RISCV_CALL_PLT:
  case eld::ELF::riscv::internal::R_RISCV_QC_E_CALL_PLT:
    return RelocationScanKind::Calls;
  case llvm::ELF::R_RISCV_TLSDESC_HI20:
  case llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12:
  case llvm::ELF::R_RISCV_TLSDESC_ADD_LO12:
  case llvm::ELF::R_RISCV_TLSDESC_CALL:
    return RelocationScanKind::TLSDESC;
  default:
    return RelocationScanKind::None;
  }
}

void RISCVRelocator::scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                                            ELFSection &Section,
                                            CopyRelocs &CopyRelocSet) {
  ResolveInfo *Sym = Reloc.getSymInfo();
  eld::IRBuilder &Builder = *getModule().getIRBuilder();
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&Input);

  // Common relocation processing for both local and global symbols.
  if (getRelocationScanKind(Reloc.getType()) == RelocationScanKind::TLSDESC) {
    if (getConfig().isBuildingExecutable()) {
      // Non-preemptible symbols in executables will be optimized or relaxed,
      // no GOT needed.
      if (!getTarget().isSymbolPreemptible(*Sym))
        return;

      // RISC-V seems to dictate how each instruction in the sequence is
      // transformed during IE/LE optimization. In particular, the instruction
      // with R_RISCV_TLSDESC_ADD_LO12 is transformed to AUIPC, although it
      // would be easier to keep the original AUIPC and remove the one with
      // R_RISCV_TLSDESC_ADD_LO12. Therefore, the new load instruction will
      // need a new relocation to indicate its base address. Reuse the
      // existing R_RISCV_TLSDESC_ADD_LO12 as this is where the new auipc will
      // be created.
      if (Reloc.getType() == llvm::ELF::R_RISCV_TLSDESC_ADD_LO12)
        getTarget().setNewBaseForTLSDESCRelaxation(Reloc);

      if (Sym->reserved() & ReserveGOT)
        return;

      RISCVGOT *G = getTarget().createGOT(GOT::TLS_IE, Sym);
      G->setValueType(GOT::TLSStaticSymbolValue);
      helper_DynRel_init(Obj, &Reloc, Sym, G, 0x0,
                         is32bit() ? llvm::ELF::R_RISCV_TLS_TPREL32
                                   : llvm::ELF::R_RISCV_TLS_TPREL64,
                         getTarget());
    } else {
      if (Sym->reserved() & ReserveGOT)
        return;
      RISCVGOT *G = getTarget().createGOT(GOT::TLS_DESC, Sym);
      helper_DynRel_init(Obj, &Reloc, Sym, G->getFirst(), 0x0,
                         llvm::ELF::R_RISCV_TLSDESC, getTarget());
    }

    Sym->setReserved(Sym->reserved() | ReserveGOT);
    return;
  }

  if (Sym->isLocal())
    scanLocalReloc(Input, Reloc, Builder, Section);
  else
    scanGlobalReloc(Input, Reloc, Builder, Section, CopyRelocSet);
}

uint32_t RISCVRelocator::getNumRelocs() const {
  return (ELF::riscv::internal::LastInternalRelocation + 1);
}

Relocation::Size
RISCVRelocator::getSize(Relocation::Type RelocationType) const {
  if (RelocDescs.count(RelocationType) == 0)
    return 0;
  return getRISCVReloc(RelocationType).Size;
}

void RISCVRelocator::scanLocalReloc(InputFile &LinkInput,
                                    Relocation &RelocToProcess,
                                    eld::IRBuilder &LinkBuilder,
                                    ELFSection &RelocSection) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();

  // Special case when the linker makes a symbol local for example linker
  // defined symbols such as _DYNAMIC
  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Address:
    if (RelocToProcess.getType() != llvm::ELF::R_RISCV_32 &&
        RelocToProcess.getType() != llvm::ELF::R_RISCV_64)
      return;
    // If building PIC object (shared library or PIC executable),
    // a dynamic relocations with RELATIVE type to this location is needed.
    // Reserve an entry in .rel.dyn
    if (getConfig().isSharedLibraryOrPIE()) {
      if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
        return;
      helper_DynRel_init(Obj, &RelocToProcess, Rsym,
                         RelocToProcess.getTargetRef()->getFragment(),
                         RelocToProcess.getTargetRef()->getOffset(),
                         llvm::ELF::R_RISCV_RELATIVE, getTarget());
      getTarget().checkAndSetHasTextRel(RelocSection);
      Rsym->setReserved(Rsym->reserved() | ReserveRel);
    }
    return;
  case RelocationScanKind::GOT: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;
    // If the GOT is used in statically linked binaries,
    // the GOT entry is enough and no relocation is needed.
    CreateGOT(Obj, RelocToProcess, !getConfig().isStaticLink(), getTarget(),
              getConfig().isNonPIEExecutable());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }
  case RelocationScanKind::TLSGD: {
    if (Rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;
    RISCVGOT *G = getTarget().createGOT(GOT::TLS_LD, Rsym);
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    if (getConfig().isStaticLink()) {
      if (getConfig().getTargetOptions().is32Bits())
        G->getFirst()->setReservedValue(static_cast<uint32_t>(1));
      else
        G->getFirst()->setReservedValue(static_cast<uint64_t>(1));
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      G->getNext()->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    // setup dyn rel for got_entry1
    helper_DynRel_init(Obj, &RelocToProcess, Rsym, G->getFirst(), 0x0,
                       is32bit() ? llvm::ELF::R_RISCV_TLS_DTPMOD32
                                 : llvm::ELF::R_RISCV_TLS_DTPMOD64,
                       getTarget());
    // The second slot has the symbol value (TLS Offset).
    G->getNext()->setValueType(GOT::SymbolValue);
    break;
  }
  case RelocationScanKind::TLSGOT: {
    if (Rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    if (Rsym->reserved() & ReserveGOT)
      return;
    RISCVGOT *G = getTarget().createGOT(GOT::TLS_IE, Rsym);
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    if (getConfig().isStaticLink() || getConfig().isBuildingExecutable()) {
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    helper_DynRel_init(Obj, &RelocToProcess, Rsym, G, 0x0,
                       is32bit() ? llvm::ELF::R_RISCV_TLS_TPREL32
                                 : llvm::ELF::R_RISCV_TLS_TPREL64,
                       getTarget());
    getTarget().setHasStaticTLS();
    break;
  }

  case RelocationScanKind::None:
  case RelocationScanKind::Calls:
  case RelocationScanKind::TLSDESC:
    break;
  }
}

void RISCVRelocator::scanGlobalReloc(InputFile &LinkInput,
                                     Relocation &RelocToProcess,
                                     eld::IRBuilder &LinkBuilder,
                                     ELFSection &RelocSection,
                                     CopyRelocs &CopyRelocs) {
  ELFObjectFile *Obj = llvm::dyn_cast<ELFObjectFile>(&LinkInput);
  // rsym - The relocation target symbol
  ResolveInfo *Rsym = RelocToProcess.getSymInfo();

  if (Rsym && Rsym->isIFunc() && getConfig().isStaticLink())
    return handleScanForNonPreemptibleIFunc(RelocToProcess, Obj);

  RISCVLDBackend &ld_backend = getTarget();
  switch (getRelocationScanKind(RelocToProcess.getType())) {
  case RelocationScanKind::Address: {
    ReservedEntryType ReservedEntryType = Relocator::None;
    bool IsSymbolPreemptible = getTarget().isSymbolPreemptible(*Rsym);

    // Absolute relocation type, symbol may needs PLT entry or
    // dynamic relocation entry
    if ((IsSymbolPreemptible) && (Rsym->getType() == ResolveInfo::Function)) {
      // create PLT for this symbol if it does not have.
      if (!(Rsym->reserved() & ReservePLT)) {
        getTarget().createPLT(Rsym);
        Rsym->setReserved(Rsym->reserved() | ReservePLT);
      }
    }

    if (ld_backend.symbolNeedsDynRel(*Rsym, (Rsym->reserved() & ReservePLT),
                                     true)) {
      ResolveInfo *AliasSym = Rsym->getAlias();
      if (ld_backend.symbolNeedsCopyReloc(RelocToProcess, *Rsym)) {
        // check if the option -z nocopyreloc is given
        if (getConfig().getOptions().hasNoCopyReloc()) {
          getConfig().raise(Diag::copyrelocs_is_error)
              << Rsym->getNameData() << LinkInput.getInput()->decoratedPath()
              << Rsym->getResolvedOrigin()->getInput()->decoratedPath();
          return;
        }
        CopyRelocs.insert(Rsym);
      } else {
        if (!checkDynamicRelocAllowed(RelocToProcess, RelocSection, true))
          return;
        helper_DynRel_init(
            Obj, &RelocToProcess, Rsym,
            RelocToProcess.getTargetRef()->getFragment(),
            RelocToProcess.getTargetRef()->getOffset(),
            IsSymbolPreemptible
                ? (is32bit() ? llvm::ELF::R_RISCV_32 : llvm::ELF::R_RISCV_64)
                : llvm::ELF::R_RISCV_RELATIVE,
            getTarget());
        ReservedEntryType = Relocator::ReserveRel;
        getTarget().checkAndSetHasTextRel(RelocSection);
      }
      if (!AliasSym && (ReservedEntryType != Relocator::None))
        Rsym->setReserved(Rsym->reserved() | ReservedEntryType);
    }
    return;
  }

  case RelocationScanKind::GOT: {
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;
    // If the GOT is used in statically linked binaries,
    // the GOT entry is enough and no relocation is needed.
    if (getConfig().isStaticLink())
      CreateGOT(Obj, RelocToProcess, false, getTarget(),
                getConfig().isNonPIEExecutable());
    else
      CreateGOT(Obj, RelocToProcess, true, getTarget(),
                getConfig().isNonPIEExecutable());
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    return;
  }

  case RelocationScanKind::Calls: {
    if (Rsym->reserved() & ReservePLT)
      return;
    if (!getConfig().isStaticLink() && ld_backend.isSymbolPreemptible(*Rsym)) {
      getTarget().createPLT(Rsym);
      Rsym->setReserved(Rsym->reserved() | ReservePLT);
    }
    return;
  }

  case RelocationScanKind::TLSGD: {
    if (Rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    // Symbol needs GOT entry, reserve entry in .got
    // return if we already create GOT for this symbol
    if (Rsym->reserved() & ReserveGOT)
      return;
    RISCVGOT *G = getTarget().createGOT(GOT::TLS_GD, Rsym);
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    if (getConfig().isStaticLink()) {
      if (is32bit())
        G->getFirst()->setReservedValue(static_cast<uint32_t>(1));
      else
        G->getFirst()->setReservedValue(static_cast<uint64_t>(1));
      G->getFirst()->setValueType(GOT::TLSStaticSymbolValue);
      G->getNext()->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    // setup dyn rel for got entries against rsym
    helper_DynRel_init(Obj, &RelocToProcess, Rsym, G->getFirst(), 0x0,
                       is32bit() ? llvm::ELF::R_RISCV_TLS_DTPMOD32
                                 : llvm::ELF::R_RISCV_TLS_DTPMOD64,
                       getTarget());
    helper_DynRel_init(Obj, &RelocToProcess, Rsym, G->getNext(), 0x0,
                       is32bit() ? llvm::ELF::R_RISCV_TLS_DTPREL32
                                 : llvm::ELF::R_RISCV_TLS_DTPREL64,
                       getTarget());

    break;
  }

  case RelocationScanKind::TLSGOT: {
    if (Rsym->getOutputSymbol()->getType() != llvm::ELF::STT_TLS)
      getConfig().raise(Diag::tls_non_tls_mix)
          << (int)RelocToProcess.getType()
          << RelocToProcess.getSymInfo()->getNameData();
    if (Rsym->reserved() & ReserveGOT)
      return;
    RISCVGOT *G = getTarget().createGOT(GOT::TLS_IE, Rsym);
    Rsym->setReserved(Rsym->reserved() | ReserveGOT);
    if (getConfig().isStaticLink() ||
        (getConfig().isBuildingExecutable() &&
         !getTarget().isSymbolPreemptible(*Rsym))) {
      G->setValueType(GOT::TLSStaticSymbolValue);
      return;
    }
    helper_DynRel_init(Obj, &RelocToProcess, Rsym, G, 0x0,
                       is32bit() ? llvm::ELF::R_RISCV_TLS_TPREL32
                                 : llvm::ELF::R_RISCV_TLS_TPREL64,
                       getTarget());
    getTarget().setHasStaticTLS();
    break;
  }

  case RelocationScanKind::None:
  case RelocationScanKind::TLSDESC:
    break;
  }
}

void RISCVRelocator::partialScanRelocation(Relocation &RelocToProcess,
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

RISCVGOT *RISCVRelocator::getTLSModuleID(ResolveInfo *R) {
  static RISCVGOT *G = nullptr;
  if (G != nullptr) {
    getTarget().recordGOT(R, G);
    return G;
  }

  // Allocate 2 got entries and 1 dynamic reloc for R_HEX_LD_GOT*
  G = getTarget().createGOT(GOT::TLS_LD, nullptr);

  helper_DynRel_init(nullptr, nullptr, nullptr, G, 0x0,
                     is32bit() ? llvm::ELF::R_RISCV_TLS_DTPMOD32
                               : llvm::ELF::R_RISCV_TLS_DTPMOD64,
                     getTarget());

  getTarget().recordGOT(R, G);
  return G;
}

namespace {

//=========================================//
// Relocation Verifier
//=========================================//
template <typename T>
Relocator::Result
VerifyRelocAsNeededHelper(Relocation &RelocToProcess, T Result,
                          const RelocationDescription &RelocDesc,
                          LinkerConfig &Config, RISCVRelocator &Parent) {
  uint32_t RelocType = RelocToProcess.getType();
  auto RelocInfo = getRISCVReloc(RelocType);
  Relocator::Result R = Relocator::OK;

  if ((RelocInfo.VerifyAlignment || RelocDesc.ForceVerify) &&
      !verifyRISCVAlignment(RelocInfo, Result))
    Config.raise(Diag::not_aligned)
        << RelocInfo.Name << RelocToProcess.getSymInfo()->getNameData()
        << RelocToProcess.getTargetPath(Config.getOptions())
        << RelocToProcess.getSourcePath(Config.getOptions())
        << RelocInfo.Alignment;

  bool Is32Bits = Config.getTargetOptions().is32Bits();
  if (RelocInfo.VerifyRange && !verifyRISCVRange(RelocInfo, Result, Is32Bits)) {
    unsigned EffectiveBits =
        getEncodingBitWidth(RelocInfo.EncType) + RelocInfo.Shift;
    if (RelocInfo.IsSigned)
      return checkSignedRange(RelocToProcess, Parent, Result, EffectiveBits);
    return reportUnsignedOverflow(RelocToProcess, Parent, Result,
                                  EffectiveBits);
  }

  if ((RelocDesc.ForceVerify) && (isTruncatedRISCV(RelocInfo, Result))) {
    Config.raise(Diag::reloc_truncated)
        << RelocInfo.Name << RelocToProcess.getSymInfo()->getNameData()
        << RelocToProcess.getTargetPath(Config.getOptions())
        << RelocToProcess.getSourcePath(Config.getOptions());
  }
  return R;
}

template <typename T>
Relocator::Result ApplyReloc(Relocation &RelocToProcess, T Result,
                             const RelocationDescription &RelocDesc,
                             LinkerConfig &Config, RISCVRelocator &Parent) {
  auto RelocInfo = getRISCVReloc(RelocToProcess.getType());

  // Verify the Relocation.
  Relocator::Result R = Relocator::OK;
  R = VerifyRelocAsNeededHelper(RelocToProcess, Result, RelocDesc, Config,
                                Parent);
  if (R != Relocator::OK)
    return R;

  // Apply the relocation.
  RelocToProcess.getTarget() =
      doRISCVReloc(RelocInfo, RelocToProcess.getTarget(), Result);
  return R;
}

//=========================================//
// Each relocation function implementation //
//=========================================//

RISCVRelocator::Result applyNone(Relocation &RelocToProcess, RISCVLDBackend &,
                                 RISCVRelocator &,
                                 RelocationDescription &RelocDesc) {
  return RISCVRelocator::OK;
}

// The low 12 bits that go with a HI20 are sign-extended, so the HI20 is rounded
// by 0x800 and the range it can reach is lower by the same amount.
Relocator::Result checkHI20Range(Relocation &RelocToProcess,
                                 RISCVRelocator &Parent, uint64_t Value,
                                 bool Is32Bits) {
  if (llvm::isInt<32>(llvm::SignExtend64(Value + 0x800, Is32Bits ? 32 : 64)))
    return Relocator::OK;
  RelocToProcess.issueSignedOverflow(Parent, Parent.getConfig(), Value,
                                     llvm::minIntN(32) - 0x800,
                                     llvm::maxIntN(32) - 0x800);
  return Relocator::Overflow;
}

RISCVRelocator::Result applyAbs(Relocation &RelocToProcess,
                                RISCVLDBackend &Backend, RISCVRelocator &Parent,
                                RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  uint64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  uint64_t A = RelocToProcess.getAddend();
  int64_t Result = S + A;

  // Manual range checks, they should be replaced with the generic mechanism,
  // once it's fixed.
  switch (RelocToProcess.getType()) {
  case ELF::riscv::internal::R_RISCV_QC_ABS20_U:
    if (!llvm::isInt<20>(Result))
      return checkSignedRange(RelocToProcess, Parent, Result, 20);
    break;
  case llvm::ELF::R_RISCV_HI20:
  case llvm::ELF::R_RISCV_TPREL_HI20: {
    bool Is32Bits = Backend.getConfig().getTargetOptions().is32Bits();
    if (checkHI20Range(RelocToProcess, Parent, Result, Is32Bits) !=
        Relocator::OK)
      return Relocator::Overflow;
    break;
  }
  }

  return ApplyReloc(RelocToProcess, Result, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyAdditive(Relocation &RelocToProcess,
                                     RISCVLDBackend &Backend,
                                     RISCVRelocator &Parent,
                                     RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  uint64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  uint64_t A = RelocToProcess.getAddend();
  uint64_t Result;

  Relocation *GroupReloc = Backend.getGroupReloc(RelocToProcess);
  Relocation::DWord TargetData =
      GroupReloc ? GroupReloc->getTarget() : RelocToProcess.getTarget();

  if (RelocToProcess.getType() >= llvm::ELF::R_RISCV_ADD8 &&
      RelocToProcess.getType() <= llvm::ELF::R_RISCV_ADD64)
    Result = TargetData + S + A;
  else if ((RelocToProcess.getType() >= llvm::ELF::R_RISCV_SUB8 &&
            RelocToProcess.getType() <= llvm::ELF::R_RISCV_SUB64) ||
           (RelocToProcess.getType() == llvm::ELF::R_RISCV_SUB6 ||
            RelocToProcess.getType() == llvm::ELF::R_RISCV_SUB_ULEB128))
    Result = TargetData - (S + A);
  else
    Result = S + A;

  RISCVRelocator::Result Res = ApplyReloc(RelocToProcess, Result, RelocDesc,
                                          Backend.getConfig(), Parent);
  if (GroupReloc)
    GroupReloc->getTarget() = RelocToProcess.getTarget();

  return Res;
}

RISCVRelocator::Result applyRel(Relocation &RelocToProcess,
                                RISCVLDBackend &Backend, RISCVRelocator &Parent,
                                RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  int64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  int64_t A = RelocToProcess.getAddend();
  int64_t P = RelocToProcess.place(Backend.getModule(), Parent.getConfig());
  int64_t Value = S + A - P;

  // TODO: This should be moved to the separate relaxation/transformation pass.
  if (RelocToProcess.getType() == llvm::ELF::R_RISCV_PCREL_HI20) {
    int64_t AbsoluteValue = S + A;
    // We would like to convert the PCREL relocation to LUI
    // a. For static linkins
    //             and
    // b. If the relocation overflows PCREL
    //             and
    // c. if the relocation would fit within LUI
    if (Backend.getConfig().isStaticLink() && !llvm::isInt<32>(Value + 0x800) &&
        llvm::isInt<32>(AbsoluteValue + 0x800)) {
      Value = AbsoluteValue;
      uint64_t instr = RelocToProcess.getTarget();
      // Convert instruction to LUI
      instr = (instr & ~0x7f) | 0x37;
      RelocToProcess.setTargetData(instr);
      RelocToProcess.setType(llvm::ELF::R_RISCV_HI20);
    } else {
      int WordSize =
          Backend.getConfig().getTargetOptions().is32Bits() ? 32 : 64;
      int64_t ResultSignExend = llvm::SignExtend64(Value + 0x800, WordSize);
      if (!llvm::isInt<32>(ResultSignExend))
        return checkSignedRange(RelocToProcess, Parent, Value, 32);
    }
  }
  return ApplyReloc(RelocToProcess, Value, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyRelLO(Relocation &RelocToProcess,
                                  RISCVLDBackend &Backend,
                                  RISCVRelocator &Parent,
                                  RelocationDescription &RelocDesc) {
  DiagnosticEngine *DiagEngine = Backend.getConfig().getDiagEngine();
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  const Relocation *HIReloc = Backend.getBaseReloc(RelocToProcess);
  if (!HIReloc)
    return RISCVRelocator::BadReloc;

  if (const Relocation *RelaxedBase =
          Backend.getNewBaseForTLSDESCRelaxation(*HIReloc))
    HIReloc = RelaxedBase;

  int64_t Value;
  if (HIReloc->getType() == llvm::ELF::R_RISCV_GOT_HI20 ||
      HIReloc->getType() == llvm::ELF::R_RISCV_TLS_GD_HI20 ||
      HIReloc->getType() == llvm::ELF::R_RISCV_TLS_GOT_HI20) {
    GOT *GOTEntry = Backend.findEntryInGOT(RelocToProcess.getSymInfo());
    if (!GOTEntry && RelocToProcess.getSymInfo()->isIFunc()) {
      auto PLTEntry = Backend.findEntryInPLT(RelocToProcess.getSymInfo());
      ASSERT(PLTEntry, "IFunc symbols must always have a PLT entry!");
      GOTEntry = PLTEntry->getGOT();
    }
    if (!GOTEntry)
      return RISCVRelocator::BadReloc;
    Value = GOTEntry->getAddr(DiagEngine);
  } else
    Value = Backend.getSymbolValuePLT(*HIReloc);

  Value += HIReloc->getAddend();

  // Since pcrel_hi and pcrel_lo can be processed in any order, we may
  // encounter the original or converted one here.
  if ((HIReloc->getType() == llvm::ELF::R_RISCV_HI20 ||
       HIReloc->getType() == llvm::ELF::R_RISCV_PCREL_HI20) &&
      Backend.getConfig().isStaticLink() &&
      !llvm::isInt<32>(
          Value + 0x800 -
          HIReloc->place(Backend.getModule(), Parent.getConfig())) &&
      llvm::isInt<32>(Value + 0x800)) {
    RelocToProcess.setType(RelocToProcess.getType() ==
                                   llvm::ELF::R_RISCV_PCREL_LO12_I
                               ? llvm::ELF::R_RISCV_LO12_I
                               : llvm::ELF::R_RISCV_LO12_S);
  } else
    Value -= HIReloc->place(Backend.getModule(), Parent.getConfig());

  return ApplyReloc(RelocToProcess, Value, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyGOT(Relocation &RelocToProcess,
                                RISCVLDBackend &Backend, RISCVRelocator &Parent,
                                RelocationDescription &RelocDesc) {
  ResolveInfo *RI = RelocToProcess.getSymInfo();
  if (!(RI->reserved() & Relocator::ReserveGOT) && !RI->isIFunc()) {
    return Relocator::BadReloc;
  }

  // Base relocation is used to find the symbol and addend.
  const Relocation *BaseReloc =
      RelocToProcess.getType() == llvm::ELF::R_RISCV_TLSDESC_LOAD_LO12 ||
              RelocToProcess.getType() == llvm::ELF::R_RISCV_TLSDESC_ADD_LO12
          ? Backend.getBaseReloc(RelocToProcess)
          : &RelocToProcess;
  if (!BaseReloc)
    return RISCVRelocator::BadReloc;

  GOT *GOTEntry = Backend.findEntryInGOT(BaseReloc->getSymInfo());
  if (!GOTEntry && BaseReloc->getSymInfo()->isIFunc()) {
    auto PLTEntry = Backend.findEntryInPLT(BaseReloc->getSymInfo());
    ASSERT(PLTEntry, "IFunc symbol must always have a PLT entry!");
    GOTEntry = PLTEntry->getGOT();
  }
  if (!GOTEntry)
    return RISCVRelocator::BadReloc;
  int64_t S = GOTEntry->getAddr(Backend.getConfig().getDiagEngine());
  int64_t A = BaseReloc->getAddend();
  int64_t P = BaseReloc->place(Backend.getModule(), Parent.getConfig());
  int64_t Result = S + A - P;

  return ApplyReloc(RelocToProcess, Result, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyJumpOrCall(Relocation &RelocToProcess,
                                       RISCVLDBackend &Backend,
                                       RISCVRelocator &Parent,
                                       RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  // Normally, relocations are resolved to the PLT if it exists for a symbol.
  // Direct calls can be optimized to use the real symbol.
  int64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  int64_t A = RelocToProcess.getAddend();
  int64_t P = RelocToProcess.place(Backend.getModule(), Parent.getConfig());

  return ApplyReloc(RelocToProcess, S + A - P, RelocDesc, Backend.getConfig(),
                    Parent);
}

// R_RISCV_ALIGN
RISCVRelocator::Result applyAlign(Relocation &RelocToProcess,
                                  RISCVLDBackend &Backend, RISCVRelocator &,
                                  RelocationDescription &RelocDesc) {
  return RISCVRelocator::OK;
}

RISCVRelocator::Result applyGPRel(Relocation &RelocToProcess,
                                  RISCVLDBackend &Backend,
                                  RISCVRelocator &Parent,
                                  RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;

  int64_t S = Backend.getSymbolValuePLT(RelocToProcess);

  // Get the symbol value always from the HIRELOC.
  const Relocation *HIReloc = Backend.getBaseReloc(RelocToProcess);
  if (HIReloc)
    S = Backend.getSymbolValuePLT(*HIReloc);

  int64_t A = RelocToProcess.getAddend();
  int64_t G = 0x0;
  LDSymbol *GpSymbol =
      Backend.getModule().getNamePool().findSymbol("__global_pointer$");
  if (GpSymbol)
    G = GpSymbol->getValue();

  int64_t Value = S + A - G;
  if (!llvm::isInt<12>(Value))
    return checkSignedRange(RelocToProcess, Parent, Value, 12);

  return ApplyReloc(RelocToProcess, S + A - G, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyXqciloAbs(Relocation &RelocToProcess,
                                      RISCVLDBackend &Backend,
                                      RISCVRelocator &Parent,
                                      RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;
  uint64_t SRaw = Backend.getSymbolValuePLT(RelocToProcess);
  int64_t S = Backend.getSignedAddress(SRaw);
  int64_t A = RelocToProcess.getAddend();
  int64_t Result = S + A;
  if (!llvm::isInt<26>(Result))
    return checkSignedRange(RelocToProcess, Parent, Result, 26);
  return ApplyReloc(RelocToProcess, Result, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyXqciloGPRel(Relocation &RelocToProcess,
                                        RISCVLDBackend &Backend,
                                        RISCVRelocator &Parent,
                                        RelocationDescription &RelocDesc) {
  if (RelocDescs.count(RelocToProcess.getType()) == 0)
    return RISCVRelocator::Unsupport;
  int64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  int64_t A = RelocToProcess.getAddend();
  int64_t G = 0;
  LDSymbol *GpSym =
      Backend.getModule().getNamePool().findSymbol("__global_pointer$");
  if (GpSym)
    G = GpSym->getValue();
  int64_t Result = S + A - G;
  if (!llvm::isInt<26>(Result))
    return checkSignedRange(RelocToProcess, Parent, Result, 26);
  return ApplyReloc(RelocToProcess, Result, RelocDesc, Backend.getConfig(),
                    Parent);
}

RISCVRelocator::Result applyCompressedLUI(Relocation &RelocToProcess,
                                          RISCVLDBackend &Backend,
                                          RISCVRelocator &Parent,
                                          RelocationDescription &RelocDesc) {
  // TODO: TEst what lld/bfd does.
  // LUI has bottom 12 bits or 4K addressible target bits 0.
  uint64_t Result =
      Backend.getSymbolValuePLT(RelocToProcess) + RelocToProcess.getAddend();
  // The bottom 12 bits are signed.
  uint64_t LoImm = llvm::SignExtend64<12>(Result);
  return ApplyReloc(RelocToProcess, Result - LoImm, RelocDesc,
                    Backend.getConfig(), Parent);
}

RISCVRelocator::Result applyCompressedLI(Relocation &RelocToProcess,
                                         RISCVLDBackend &Backend,
                                         RISCVRelocator &Parent,
                                         RelocationDescription &RelocDesc) {
  int64_t S = Backend.getSymbolValuePLT(RelocToProcess);
  int64_t A = RelocToProcess.getAddend();
  return ApplyReloc(RelocToProcess, S + A, RelocDesc, Backend.getConfig(),
                    Parent);
}

Relocator::Result unsupported(Relocation &RelocToProcess, RISCVLDBackend &,
                              RISCVRelocator &,
                              RelocationDescription &RelocDesc) {
  return RISCVRelocator::Unsupport;
}

RISCVRelocator::Result applyTprelAdd(Relocation &RelocToProcess,
                                     RISCVLDBackend &, RISCVRelocator &,
                                     RelocationDescription &RelocDesc) {
  // TODO: Add support for R_RISCV_TPREL_ADD type relaxation
  return RISCVRelocator::OK;
}

// R_RISCV_VENDOR
RISCVRelocator::Result applyVendor(Relocation &RelocToProcess, RISCVLDBackend &,
                                   RISCVRelocator &,
                                   RelocationDescription &RelocDesc) {
  return RISCVRelocator::OK;
}

} // anonymous namespace

void RISCVRelocator::handleScanForNonPreemptibleIFunc(Relocation &R,
                                                      ELFObjectFile *Obj) {
  ResolveInfo *RI = R.getSymInfo();
  Relocator::Type RelocType = R.getType();

  bool IsValidRelocForIFunc = isRegularAddressInstrRelocation(RelocType) ||
                              isAbsDataRelocation(RelocType) ||
                              isControlFlowRelocation(RelocType);

  if (!IsValidRelocForIFunc) {
    getConfig().raise(Diag::warn_invalid_reloc_for_ifunc)
        << getName(RelocType)
        << RI->getDecoratedName(getConfig().getOptions().shouldDemangle());
  }

  if (isRegularGOTInstrRelocation(RelocType))
    RI->setIFuncNeedsGOT();
  if (isAbsDataRelocation(RelocType) ||
      isAbsOrPCRELAddressInstrRelocation(RelocType))
    RI->setIFuncDirectRef();

  if (RI->reserved() & Relocator::ReservePLT)
    return;

  getTarget().createPLT(RI, /*isIRelative=*/true);
  RI->setReserved(RI->reserved() | Relocator::ReservePLT);
}

bool RISCVRelocator::isRegularGOTInstrRelocation(
    Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_RISCV_GOT_HI20:
    return true;
  default:
    return false;
  }
}

bool RISCVRelocator::isAbsDataRelocation(Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_RISCV_32:
  case llvm::ELF::R_RISCV_64:
    return true;
  default:
    return false;
  }
}

bool RISCVRelocator::isAbsOrPCRELAddressInstrRelocation(
    Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_RISCV_HI20:
  case llvm::ELF::R_RISCV_PCREL_HI20:
  case llvm::ELF::R_RISCV_LO12_S:
  case llvm::ELF::R_RISCV_LO12_I:
    return true;
  }
  return false;
}

bool RISCVRelocator::isRegularAddressInstrRelocation(
    Relocation::Type RelocType) const {
  return isRegularGOTInstrRelocation(RelocType) ||
         isAbsOrPCRELAddressInstrRelocation(RelocType) ||
         RelocType == llvm::ELF::R_RISCV_PCREL_LO12_I ||
         RelocType == llvm::ELF::R_RISCV_PCREL_LO12_S;
}

bool RISCVRelocator::isControlFlowRelocation(Relocation::Type RelocType) const {
  switch (RelocType) {
  case llvm::ELF::R_RISCV_CALL:
  case llvm::ELF::R_RISCV_CALL_PLT:
  case llvm::ELF::R_RISCV_JAL:
  case llvm::ELF::R_RISCV_BRANCH:
  case llvm::ELF::R_RISCV_RVC_BRANCH:
  case llvm::ELF::R_RISCV_RVC_JUMP:
    return true;
  default:
    return false;
  }
}
} // namespace eld
