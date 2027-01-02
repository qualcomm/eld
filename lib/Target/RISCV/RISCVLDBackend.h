//===- RISCVLDBackend.h----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#ifndef RISCV_LDBACKEND_H
#define RISCV_LDBACKEND_H

#include "RISCVGOT.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/GNULDBackend.h"
#include "llvm/ADT/DenseSet.h"
#include <unordered_set>

namespace eld {

class LinkerConfig;
class RISCVInfo;
class RISCVAttributeFragment;
class RISCVTableJumpFragment;
class RISCVILUTFragment;
class RISCVPLT;
class RISCVRelaxationStats;

//===----------------------------------------------------------------------===//
/// RISCVLDBackend - linker backend of RISCV target of GNU ELF format
///
class RISCVLDBackend : public GNULDBackend {
public:
  RISCVLDBackend(LinkerConfig &Config, Module &LinkModule, RISCVInfo *Info);

  ~RISCVLDBackend() override;

  void initializeAttributes() override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}

  void initTargetSections(ObjectBuilder &Builder) override;

  void initDynamicSections(InputFile &) override;

  void initTargetSymbols() override;

  bool initBRIslandFactory() override;

  bool initStubFactory() override;

  bool hasRelax(const Relocation &R) const {
    return RelocsWithRelax.find(&R) != RelocsWithRelax.end();
  }

  void preRelaxation() override;

  void mayBeRelax(int Pass, bool &Finished) override;

  // Commits deferred relaxation edits once relax()'s fixed-point loop
  // finishes.
  void postRelax(bool &Finished) override;

  /// getTargetSectionOrder - compute the layout order of RISCV target section
  unsigned int getTargetSectionOrder(const ELFSection &Section) const override;

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  void reserveTargetDynamicEntries() override;
  void applyTargetDynamicEntries() override;

  void evaluateTargetSymbolsBeforeRelaxation() override;

  Stub *getBranchIslandStub(Relocation *RelocToProcess,
                            int64_t TargetValue) const override {
    return nullptr;
  }

  bool validateArchOpts() const override;

  void doPreLayout() override;

  bool handleRelocation(ELFSection *RelocSection, Relocation::Type RelocType,
                        LDSymbol &Symbol, uint32_t RelocOffset,
                        Relocation::Address Addend) override;

  // Handle the relocations that handleRelocation() could not process.
  bool handlePendingRelocations(ELFSection *S) override;

  virtual bool readSection(InputFile &Input, ELFSection *S) override;

  bool shouldIgnoreRelocSync(Relocation *RelocToProcess) const override;

  void translatePseudoRelocation(Relocation *Reloc);

  Relocation::Type
      getRemappedInternalRelocationType(Relocation::Type) const override;

  Relocation::Type getCopyRelType() const override;

  // ---  GOT Support ------
  RISCVGOT *createGOT(GOT::GOTType T, ResolveInfo *Sym);

  void recordGOT(ResolveInfo *, RISCVGOT *);

  void recordGOTPLT(ResolveInfo *, RISCVGOT *);

  RISCVGOT *findEntryInGOT(ResolveInfo *) const;

  bool addSymbolToOutput(ResolveInfo *Info) override;

  // ----------------------- GC override ----------------------------
  std::optional<bool>
  shouldProcessSectionForGC(const ELFSection &Sec) const override;

  // ---------------------  PLT Support ---------------------------
  RISCVPLT *createPLT(ResolveInfo *Sym, bool IsIRelative = false);

  void recordPLT(ResolveInfo *, RISCVPLT *);

  RISCVPLT *findEntryInPLT(ResolveInfo *) const;

  void notePendingRelaxation(RegionFragmentEx &Region) {
    FragmentsWithPendingRelaxEdits.insert(&Region);
  }

  // ---------------------  Dynamic relocation support ------------
  bool hasSymInfo(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_RISCV_RELATIVE)
      return false;
    if (X->getSymInfo() && X->getSymInfo()->getBinding() == ResolveInfo::Local)
      return false;
    return true;
  }

  DynRelocType getDynRelocType(const Relocation *X) const override {
    // RISCV uses word deposits as GLOB_DAT on
    // other targets
    if (X->getType() == llvm::ELF::R_RISCV_32 ||
        X->getType() == llvm::ELF::R_RISCV_64)
      return DynRelocType::GLOB_DAT;
    if (X->getType() == llvm::ELF::R_RISCV_JUMP_SLOT)
      return DynRelocType::JMP_SLOT;
    if (X->getType() == llvm::ELF::R_RISCV_RELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_RISCV_IRELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_RISCV_TLS_DTPMOD32 ||
        X->getType() == llvm::ELF::R_RISCV_TLS_DTPMOD64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPMOD_LOCAL;
      return DynRelocType::DTPMOD_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_RISCV_TLS_DTPREL32 ||
        X->getType() == llvm::ELF::R_RISCV_TLS_DTPREL64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPREL_LOCAL;
      return DynRelocType::DTPREL_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_RISCV_TLS_TPREL32 ||
        X->getType() == llvm::ELF::R_RISCV_TLS_TPREL64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TPREL_LOCAL;
      return DynRelocType::TPREL_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_RISCV_TLSDESC) {
      if (X->getSymInfo() &&
          (X->getSymInfo()->getBinding() == ResolveInfo::Local ||
           X->getSymInfo()->getVisibility() != ResolveInfo::Default))
        return DynRelocType::TLSDESC_LOCAL;
      return DynRelocType::TLSDESC_GLOBAL;
    }
    return DynRelocType::DEFAULT;
  }

  std::size_t PLTEntriesCount() const override { return PLTEntries.size(); }

  std::size_t GOTEntriesCount() const override { return GOTEntries.size(); }

  void doCreateProgramHdrs() override;

  int getNumReservedSegments() const override;

  void addTargetSpecificSegments() override;

  void setDefaultConfigs() override;

  Relocation *getGroupReloc(const Relocation &R) const {
    auto Reloc = GroupRelocs.find(&R);
    if (Reloc == GroupRelocs.end())
      return nullptr;
    return Reloc->second;
  }

  Relocation *getBaseReloc(const Relocation &R) const {
    auto Reloc = BaseRelocs.find(&R);
    if (Reloc == BaseRelocs.end())
      return nullptr;
    return Reloc->second;
  }

  const Relocation *
  getNewBaseForTLSDESCRelaxation(const Relocation &BaseReloc) const {
    auto It = HiToIELoadBase.find(&BaseReloc);
    if (It != HiToIELoadBase.end())
      return It->second;
    return nullptr;
  }

  void setNewBaseForTLSDESCRelaxation(const Relocation &R) {
    const Relocation *HIReloc = getBaseReloc(R);
    HiToIELoadBase[HIReloc] = &R;
  }

  // Get the value of the symbol, using the PLT slot if one exists.
  Relocation::Address getSymbolValuePLT(const Relocation &R);
  Relocation::Address getSymbolValuePLT(ResolveInfo &Sym);

  // Interpret a raw address as a signed value at the target's pointer width.
  // On a 32-bit target, truncate to 32 bits (applying the same wraparound the
  // processor would) and then sign-extend for range checks; on a 64-bit target
  // the address is already the right width.
  int64_t getSignedAddress(uint64_t Addr) const {
    return getConfig().getTargetOptions().is32Bits()
               ? llvm::SignExtend64<32>(Addr)
               : (int64_t)Addr;
  }

private:
  void initTableJump();
  void initILUT();

  // This is `handleRelocation` for internal RISC-V relocations IDs.
  bool handleVendorRelocation(ELFSection *RelocSection,
                              Relocation::Type InternalType, LDSymbol &Symbol,
                              uint32_t RelocOffset, Relocation::Address Addend);

  void relaxDeleteBytes(llvm::StringRef Name, RegionFragmentEx &Region,
                        Relocation *Reloc, uint64_t Offset, unsigned NumBytes,
                        uint32_t NopBytes = 0);

  void reportMissedRelaxation(llvm::StringRef Name, RegionFragmentEx &Region,
                              uint64_t Offset, unsigned NumBytes,
                              const ResolveInfo *Sym);

  /// Which range check a deferred relaxation needs re-verified against.
  enum class RelaxKind {
    CallToJal,
    CallToCJ,
    LuiGp,
    PcGp,
    ZeroPage,
  };

  // An AUIPC+JALR -> JAL/C.J relaxation candidate, re-verified once every
  // pass has run.
  struct CallRelaxRecord {
    Relocation *Reloc;
    RegionFragmentEx *Region;
    RelaxKind Kind; // CallToJal or CallToCJ -> which range to check
    bool Dropped = false;
  };
  std::vector<CallRelaxRecord> CallRelaxRecords;

  // One relocation's half of a GP-relative or zero-page relaxation
  // candidate (the HI whose instruction gets deleted, or the LO rewritten
  // in place).
  // HIReloc is whichever relocation's symbol/addend the range check should
  // use: itself for the HI entry, for LuiGp's/ZeroPage's LO entry, and for
  // ZeroPage's own HI entry; the real HI (via getBaseReloc()) for PcGp's LO
  // entry.
  struct GPRelaxRecord {
    Relocation *EditReloc;
    Relocation *HIReloc;
    RegionFragmentEx *Region;
    RelaxKind Kind; // LuiGp, PcGp, or ZeroPage
    bool Dropped = false;
  };
  std::vector<GPRelaxRecord> GPRelaxRecords;

  // R_RISCV_ALIGN relocations with a deferred deletion from the most
  // recent ALIGN pass, undone and re-decided if a rollback invalidates them.
  llvm::DenseSet<Relocation *> AppliedAlignRelocs;

  // Re-verifies call relaxation candidates; drops (nothing to restore) any
  // that no longer fit. Returns whether anything was dropped.
  bool verifyAndRollbackCallRelaxations();

  // Same as above, for GP-relative relaxation candidates.
  bool verifyAndRollbackGPRelaxations();

  // Undoes every ALIGN edit in AppliedAlignRelocs so mayBeRelax() can
  // re-decide them, then clears the set.
  void undoAlignRelaxations();

  bool isGOTReloc(const Relocation &Reloc) const;

  bool doRelaxationCall(Relocation *R);
  bool doRelaxationJal(Relocation *R);
  bool doRelaxationQCCall(Relocation *R);

  bool doRelaxationLui(Relocation *R, Relocation::DWord G);
  bool doRelaxationQCELi(Relocation *R, Relocation::DWord G);

  bool doRelaxationQCAccess32(Relocation *QCELiReloc, Relocation *AccessReloc,
                              Relocation::DWord G);
  bool doRelaxationQCAccess16(Relocation *QCELiReloc, Relocation *AccessReloc,
                              Relocation::DWord G);

  // Decoded load/store instruction info for QC ACCESS relaxation.
  struct QCAccess {
    // Loads come first so isLoad() is a cheap comparison.
    enum class Operation { Unknown, Lb, Lbu, Lh, Lhu, Lw, Sb, Sh, Sw };
    Operation Op = Operation::Unknown;
    uint32_t Size = 0;  // access instruction size (in bytes)
    unsigned Reg = -1;  // destination (load) or source data (store) register
    int64_t Offset = 0; // immediate offset in the original access instruction

    bool isValid() const { return Op != Operation::Unknown; }
    bool isLoad() const { return Op <= Operation::Lw; }

    uint32_t build32Bit(unsigned BaseReg) const;
    uint64_t build48Bit(unsigned BaseReg) const;
  };
  bool doRelaxationQCAccessCommon(Relocation *QCELiReloc,
                                  Relocation *AccessReloc, Relocation::DWord G,
                                  QCAccess Access);

  bool doRelaxationAlign(Relocation *R);

  bool doRelaxationPC(Relocation *R, Relocation::DWord G);
  bool doRelaxationGOT(Relocation &R);

  bool doRelaxationTLSDESC(Relocation &R, bool Relax);

  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelEntrySize() override { return 0; }

  /// getRelaEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override {
    if (getConfig().getTargetOptions().is32Bits())
      return 12;
    return 24;
  }

  uint64_t maxBranchOffset() override { return 0; }

  bool checkABIStr(llvm::StringRef Abi) const;

  bool finalizeScanRelocations() override;

  template <unsigned N>
  bool fitsInGP(Relocation::DWord, Relocation::DWord, Fragment *Frag,
                ELFSection *TargetSection, size_t) const;

  bool DoesOverrideMerge(ELFSection *RelocSection) const override;

  ELFSection *mergeSection(ELFSection *RelocSection) override;

  void recordRelaxationStats(ELFSection &, size_t NumBytesDeleted,
                             size_t NumBytesNotDeleted);

  /// postProcessing - Backend can do any needed modification in the final stage
  eld::Expected<void> postProcessing(llvm::FileOutputBuffer &Output) override;

  const llvm::SmallVectorImpl<const Relocation *> *
  getBaseRelocRefs(const Relocation &R) const {
    auto Refs = BaseRelocRefs.find(&R);
    if (Refs == BaseRelocRefs.end())
      return nullptr;
    return &Refs->second;
  }

  void setRelocGOTLoadRelaxed(const Relocation *R) {
    RelaxedGOTLoadRelocs.insert(R);
  }

  bool relocWasGOTLoadRelaxed(const Relocation *R) const {
    return RelaxedGOTLoadRelocs.count(R);
  }

  bool allGOTLOsRelaxable(const Relocation &HIReloc) const;

private:
  ELFSection *createGOTSection(InputFile &InputFile);
  ELFSection *createGOTPLTSection(InputFile &InputFile);
  ELFSection *createPLTSection(InputFile &InputFile);

  void defineGOTSymbol(Fragment &);

  /// A map to track the first relocation at one location. Multiple relocations
  /// at one location should be applied consecutively, and not override each
  /// other. Since we are caching the value in the relocation object, it is
  /// important to update the cached value in the very first relocation in a
  /// group.
  llvm::DenseMap<const Relocation *, Relocation *> GroupRelocs;

  /// A map to keep track of the relocation that defines the base address for
  /// relative relocations. This is a concept in RISC-V and applies to
  /// relocations consisting of a HI20 and LO12 pairs.
  llvm::DenseMap<const Relocation *, Relocation *> BaseRelocs;

  /// Identify relocations that have an associated R_RISCV_RELAX.
  llvm::DenseSet<const Relocation *> RelocsWithRelax;

private:
  /// RISCV Attribute Section
  ELFSection *getRISCVAttributeSection() const { return RISCVAttributeSection; }
  void setRISCVAttributeSection(ELFSection *Section) {
    RISCVAttributeSection = Section;
  }

  ELFSection *RISCVAttributeSection = nullptr;
  ELFSection *TableJumpSection = nullptr;
  ELFSection *ILUTSection = nullptr;
  /// RISCV Attribute Fragment
  RISCVAttributeFragment *AttributeFragment = nullptr;
  RISCVTableJumpFragment *TableJumpFragment = nullptr;
  RISCVILUTFragment *ILUTFragment = nullptr;
  bool TableJumpInitialized = false;
  bool ILUTInitialized = false;
  bool ILUTApplied = false;
  LDSymbol *JumpVectorTableBaseSymbol = nullptr;
  LDSymbol *ILUTBaseSymbol = nullptr;
  LDSymbol *ILUTDoubleEntryEndSymbol = nullptr;

  llvm::DenseMap<ResolveInfo *, RISCVGOT *> GOTEntries;
  llvm::DenseMap<ResolveInfo *, RISCVGOT *> GOTPLTEntries;
  llvm::DenseMap<ResolveInfo *, RISCVPLT *> PLTEntries;
  std::vector<ResolveInfo *> LabeledSymbols;
  std::unordered_set<Relocation *> DisableGPRelocs;
  Relocator *TargetRelocator = nullptr;
  LDSymbol *GlobalPointerSymbol = nullptr;
  ELFSection *GlobalPointerSection = nullptr;
  ELFSection *SmallDataSection = nullptr;
  std::unordered_map<void *, LinkStats *> Stats;
  RISCVRelaxationStats *ModuleStats = nullptr;
  std::unordered_map<ELFSection *, std::unordered_map<uint32_t, Relocation *>>
      SectionRelocMap;

  // A map from HI relocations to the relocations that should be used as a base
  // address for the load instruction during TLSDESC to IE optimization.
  std::unordered_map<const Relocation *, const Relocation *> HiToIELoadBase;

  // A map to keep track of all relocations referencing a particular
  // base relocation. This is effectively a reverse-mapping of `baseRelocs`.
  llvm::DenseMap<const Relocation *, llvm::SmallVector<const Relocation *, 1>>
      BaseRelocRefs;

  llvm::DenseSet<const Relocation *> RelaxedGOTLoadRelocs;

  // Fragments with a pending (uncommitted) RelaxPlan, recorded by
  // relaxDeleteBytes() and applied once by postRelax().
  llvm::DenseSet<RegionFragmentEx *> FragmentsWithPendingRelaxEdits;

  // postRelax() settle-loop state, carried across successive calls.
  bool PostRelaxNeedsAlignRedecision = false;
  bool PostRelaxLayoutChanged = false;
  int PostRelaxRounds = 0;
};
} // namespace eld

#endif
