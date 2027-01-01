//===- AArch64LDBackend.h--------------------------------------------------===//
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

#ifndef TARGET_AARCH64_AARCH64LDBACKEND_H
#define TARGET_AARCH64_AARCH64LDBACKEND_H

#include "AArch64ErrataFactory.h"
#include "AArch64ErrataIslandFactory.h"
#include "AArch64GOT.h"
#include "AArch64NoteGNUPropertyFragment.h"
#include "AArch64PLT.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Target/GNULDBackend.h"
#include <vector>

namespace eld {

class LinkerConfig;
class TargetInfo;
class AArch64GOT;
class AArch64PLT;

//===----------------------------------------------------------------------===//
/// AArch64LDBackend - linker backend of AArch64 target of GNU ELF format
///
class AArch64LDBackend : public GNULDBackend {
public:
  AArch64LDBackend(LinkerConfig &Config, Module &LinkModule, TargetInfo *Info);
  ~AArch64LDBackend() override;

public:
  /// initTargetSections - initialize target dependent sections in output.
  void initTargetSections(ObjectBuilder &) override;

  /// Create dynamic input sections in an input file.
  void initDynamicSections(InputFile &) override;

  /// initTargetSymbols - initialize target dependent symbols in output.
  void initTargetSymbols() override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}

  /// initBRIslandFactory - initialize the branch island factory for relaxation
  bool initBRIslandFactory() override;

  /// initStubFactory - initialize the stub factory for relaxation
  bool initStubFactory() override;

  /// doPreLayout - Backend can do any needed modification before layout
  void doPreLayout() override;

  void reserveTargetDynamicEntries() override;
  void applyTargetDynamicEntries() override;

  /// getTargetSectionOrder - compute the layout order of AArch64 target
  /// sections
  unsigned int getTargetSectionOrder(const ELFSection &Section) const override;

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  /// Currently is only used to create GOT entries for ifunc with direct refs
  bool finalizeScanRelocations() override;

  void setOptions() override;

  void initSegmentFromLinkerScript(ELFSegment *Segment) override;

  ELFSection *getTData() const { return TLSDataSection; }

  ELFSection *getTBSS() const { return TLSBSSSection; }

  bool scanErrata843419();

  Relocation::Type getCopyRelType() const override;

  // ---  GOT Support ------
  AArch64GOT *createGOT(GOT::GOTType Type, ResolveInfo *Symbol,
                        bool SkipPLTRef = false);

  void recordGOT(ResolveInfo *, AArch64GOT *);

  void recordGOTPLT(ResolveInfo *, AArch64GOT *);

  AArch64GOT *findEntryInGOT(ResolveInfo *) const;

  // ---  PLT Support ------
  AArch64PLT *createPLT(ResolveInfo *Symbol, bool IsIRelative = false);

  void recordPLT(ResolveInfo *, AArch64PLT *);

  AArch64PLT *findEntryInPLT(ResolveInfo *) const;

  bool hasSymInfo(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_AARCH64_IRELATIVE)
      return false;
    if (X->getType() == llvm::ELF::R_AARCH64_RELATIVE)
      return false;
    if (X->getType() == llvm::ELF::R_AARCH64_AUTH_RELATIVE)
      return false;
    if (X->getSymInfo() && X->getSymInfo()->getBinding() == ResolveInfo::Local)
      return false;
    return true;
  }

  DynRelocType getDynRelocType(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_AARCH64_GLOB_DAT)
      return DynRelocType::GLOB_DAT;
    if (X->getType() == llvm::ELF::R_AARCH64_JUMP_SLOT)
      return DynRelocType::JMP_SLOT;
    if (X->getType() == llvm::ELF::R_AARCH64_ABS64)
      return DynRelocType::WORD_DEPOSIT;
    if (X->getType() == llvm::ELF::R_AARCH64_RELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_AARCH64_AUTH_RELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_AARCH64_IRELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_AARCH64_TLSDESC) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TLSDESC_LOCAL;
      return DynRelocType::TLSDESC_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_AARCH64_TLS_TPREL64) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TPREL_LOCAL;
      return DynRelocType::TPREL_GLOBAL;
    }
    return DynRelocType::DEFAULT;
  }

  Relocation *findRelativeReloc(const Relocation *Reloc) const;

  Stub *getBranchIslandStub(Relocation *, int64_t) const override;

  int64_t getPLTAddr(ResolveInfo *Info) const override;

  bool readSection(InputFile &Input, ELFSection *S) override;

  bool DoesOverrideMerge(ELFSection *Section) const override;

  ELFSection *mergeSection(ELFSection *Section) override;

  bool processInputFiles(std::vector<InputFile *> &Inputs) override;

  void initializeAttributes() override;

  std::size_t PLTEntriesCount() const override { return PLTEntries.size(); }

  std::size_t GOTEntriesCount() const override { return GOTEntries.size(); }

  // Get the size of static TCB to account for alignment
  static uint64_t getStaticTCBSize() { return StaticTCBSize; }

  /// postLayout - Backend can do any needed modification after layout
  void doPostLayout() override;

private:
  ELFSection *createGOTSection(InputFile &InputFile);
  ELFSection *createGOTPLTSection(InputFile &InputFile);
  ELFSection *createPLTSection(InputFile &InputFile);

  /// maxBranchOffset
  /// FIXME:
  uint64_t maxBranchOffset() override { return 0x0; }

  void mayBeRelax(int Pass, bool &Finished) override;

  /// getRelEntrySize - the size in BYTE of rel type relocation
  size_t getRelEntrySize() override { return 16; }

  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override { return 24; }

  /// LTO Flow Setup
  bool ltoCallExternalAssembler(const std::string &Input,
                                std::string RelocModel,
                                const std::string &Output) override;

  bool isErratum843419Sequence(uint32_t Insn1, uint32_t Insn2, uint32_t Insn3);

  void createErratum843419Stub(Fragment *Frag, uint32_t Offset);

  // Read features from GNU property sections.
  template <class ELFT>
  bool readGNUProperty(InputFile &Input, ELFSection *S, uint32_t &Features);

  // Reads the features from .ARM.attributes.
  void readBuildAttributes(InputFile &Input, ELFSection *S, uint32_t &Features);

  // Saves the features of one input file.
  void saveFeatures(InputFile &Input, uint32_t Features);

  bool processInputFile(InputFile *In);

  // Create GNU property section.
  void createGNUPropertySection(bool);
  ELFSection *getGNUPropertySection() const { return GNUPropertySection; }
  void setGNUPropertySection(ELFSection *Section) {
    GNUPropertySection = Section;
  }

  // Update TCB size to support TLS alignment
  void setupStaticTCBForTLSSupport();

private:
  AArch64ErrataFactory *Erratum843419StubFactory = nullptr;

  AArch64ErrataIslandFactory *Erratum843419IslandFactory = nullptr;

  Relocator *TargetRelocator = nullptr;

  ELFSection *TLSDataSection = nullptr;
  ELFSection *TLSBSSSection = nullptr;
  /// GNU Property section
  ELFSection *GNUPropertySection = nullptr;
  /// GNU Property fragment
  AArch64NoteGNUPropertyFragment *GNUPropertyFragment = nullptr;
  llvm::DenseMap<ResolveInfo *, AArch64GOT *> GOTEntries;
  llvm::DenseMap<ResolveInfo *, AArch64GOT *> GOTPLTEntries;
  llvm::DenseMap<ResolveInfo *, AArch64PLT *> PLTEntries;
  std::unordered_map<InputFile *, uint32_t> GNUPropertyFeaturesByInput;
  /// The static TLS block contains an optional gap at the beginning,
  /// that is followed by an optional alignment padding. The TLS variables
  /// are stored after the alignment padding. This member stores the
  /// offset in the static TLS block from where the variables start.
  static uint64_t StaticTCBSize;
};
} // namespace eld

#endif
