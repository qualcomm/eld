//===- x86_64LDBackend.h---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef X86_64_LDBACKEND_H
#define X86_64_LDBACKEND_H

#include "eld/Config/LinkerConfig.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/GNULDBackend.h"
#include "x86_64PLT.h"
#include "llvm/BinaryFormat/ELF.h"
#include <unordered_set>

namespace eld {

class LinkerConfig;
class x86_64Info;

//===----------------------------------------------------------------------===//
/// x86_64LDBackend - linker backend of x86_64 target of GNU ELF format
///
class x86_64LDBackend : public GNULDBackend {
public:
  x86_64LDBackend(LinkerConfig &Config, Module &LinkModule, x86_64Info *Info);

  ~x86_64LDBackend() override;

  void initializeAttributes() override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantII; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}

  void initTargetSections(ObjectBuilder &Builder) override;

  /// Create dynamic input sections in an input file.
  void initDynamicSections(InputFile &) override;

  void initTargetSymbols() override;

  bool initBRIslandFactory() override;

  bool initStubFactory() override;

  bool shouldIgnoreRelocSync(Relocation *Reloc) const override;

  eld::Expected<void> postProcessing(llvm::FileOutputBuffer &Output) override;

  /// getTargetSectionOrder - compute the layout order of target section
  unsigned int getTargetSectionOrder(const ELFSection &Section) const override;

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  uint64_t getDefaultTombstoneValue(const Relocation *R) const override;

  void reserveTargetDynamicEntries() override;
  void applyTargetDynamicEntries() override;

  void doCreateProgramHdrs() override { return; }

  Stub *getBranchIslandStub(Relocation *RelocToProcess,
                            int64_t TargetValue) const override {
    return nullptr;
  }

  Relocation::Type getCopyRelType() const override;

  // ---  GOT Support ------
  x86_64GOT *createGOT(GOT::GOTType T, ResolveInfo *Sym);

  void recordGOT(ResolveInfo *, x86_64GOT *);

  void recordGOTPLT(ResolveInfo *, x86_64GOT *);

  x86_64GOT *findEntryInGOT(ResolveInfo *) const;

  // ---  PLT Support ------
  // Create a PLT entry for a symbol. If isIRelative is true, emit an
  // IRELATIVE relocation targeting the GOTPLT slot and build a PLT entry
  // suitable for eager binding (no PLT0 back-edge).
  x86_64PLT *createPLT(ResolveInfo *Sym, bool IsIRelative = false);

  void recordPLT(ResolveInfo *, x86_64PLT *);

  x86_64PLT *findEntryInPLT(ResolveInfo *) const;

  std::size_t PLTEntriesCount() const override { return PLTEntries.size(); }

  std::size_t GOTEntriesCount() const override { return GOTEntries.size(); }

  void setDefaultConfigs() override;

  void doPreLayout() override;

  /// Returns true if the relocation is eligible for GOTPCRELX relaxation.
  /// Checks: type R_X86_64_GOTPCRELX, addend == -4, non-preemptible,
  /// not IFUNC, and opcode is MOV/CALL/JMP (read directly from the input
  /// fragment). Relaxation is disabled for partial links.
  bool isGOTPCRELXRelaxable(const Relocation *Reloc) const;

  /// Records a relocation that the scan phase has decided to relax, so that
  /// postProcessing can iterate only these candidates instead of re-walking
  /// every relocation. Thread-safe: called from the parallel scan under the
  /// relocator mutex.
  void recordGOTPCRELXRelaxCandidate(Relocation *Reloc) {
    GOTPCRELXRelaxCandidates.insert(Reloc);
  }

  /// Returns true if this relocation was recorded as a relaxation candidate
  /// during the scan phase. O(1) lookup used by shouldIgnoreRelocSync and
  /// the apply-path guard to avoid re-deriving relaxability.
  bool isGOTPCRELXRelaxCandidate(Relocation *Reloc) const {
    return GOTPCRELXRelaxCandidates.count(Reloc) != 0;
  }

  DynRelocType getDynRelocType(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_X86_64_GLOB_DAT)
      return DynRelocType::GLOB_DAT;
    if (X->getType() == llvm::ELF::R_X86_64_JUMP_SLOT)
      return DynRelocType::JMP_SLOT;
    if (X->getType() == llvm::ELF::R_X86_64_RELATIVE ||
        X->getType() == llvm::ELF::R_X86_64_IRELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_X86_64_DTPMOD64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPMOD_LOCAL;
      return DynRelocType::DTPMOD_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_X86_64_DTPOFF64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPREL_LOCAL;
      return DynRelocType::DTPREL_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_X86_64_TPOFF64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TPREL_LOCAL;
      return DynRelocType::TPREL_GLOBAL;
    }
    return DynRelocType::DEFAULT;
  }

  bool hasSymInfo(const Relocation *X) const override {
    if (!X->getSymInfo()) {
      return false;
    }
    if (X->getType() == llvm::ELF::R_X86_64_RELATIVE ||
        X->getType() == llvm::ELF::R_X86_64_IRELATIVE)
      return false; // RELATIVE and IRELATIVE relocations do not encode a symbol
    if (X->getSymInfo()->getBinding() == ResolveInfo::Local)
      return false; // locals are not in .dynsym
    return true;
  }

private:
  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelEntrySize() override { return 0; }

  /// getRelaEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override { return 24; }

  uint64_t maxBranchOffset() override { return 0; }

  enum class GOTPCRELXOpcode { MOV, CALL, JMP, Unknown };
  GOTPCRELXOpcode getGOTPCRELXOpcode(uint8_t Op, uint8_t Modrm) const;

  /// Rewrites the GOT-indirect instruction referenced by a single relaxation
  /// candidate into its PC-relative form, patching the output buffer.
  /// Returns an error (and does not patch) if the displacement overflows a
  /// signed 32-bit field.
  eld::Expected<void> relaxGOTPCRELXReloc(Relocation *Reloc, uint8_t *Buf);

  /// Iterates the cached relaxation candidates and rewrites each one.
  eld::Expected<void> doRelax(llvm::FileOutputBuffer &Output);

  LDSymbol *getEndOfImageSymbol() const { return EndOfImageSymbol; }
  void setEndOfImageSymbol(LDSymbol *Symbol) { EndOfImageSymbol = Symbol; }

private:
  Relocator *TargetRelocator = nullptr;

  LDSymbol *EndOfImageSymbol = nullptr;
  // Tracks .rela.plt entry index
  // RelaPLTIndex starts at 0 for the first function PLT entry
  uint32_t RelaPLTIndex = 0;

  llvm::DenseMap<ResolveInfo *, x86_64GOT *> GOTEntries;
  llvm::DenseMap<ResolveInfo *, x86_64GOT *> GOTPLTEntries;
  llvm::DenseMap<ResolveInfo *, x86_64PLT *> PLTEntries;
  /// Relocations selected for GOTPCRELX relaxation during the scan phase.
  /// Populated under the relocator mutex; consumed single-threaded in
  /// postProcessing. unordered_set for O(1) membership checks in
  /// shouldIgnoreRelocSync and the apply-path guard.
  std::unordered_set<Relocation *> GOTPCRELXRelaxCandidates;
};
} // namespace eld

#endif
