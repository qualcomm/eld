//===- ARMLDBackend.h------------------------------------------------------===//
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

#ifndef TARGET_ARM_ARMLDBACKEND_H
#define TARGET_ARM_ARMLDBACKEND_H

#include "ARMGOT.h"
#include "ARMPLT.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/Memory.h"
#include "eld/Target/GNULDBackend.h"

#define THM_MAX_BRANCH_BITS 23
#define THM2_MAX_BRANCH_BITS 25

namespace eld {

class LinkerConfig;
class TargetInfo;
class ARMAttributeFragment;
class EXIDXFragment;
class EXIDXSentinelFragment;

//===----------------------------------------------------------------------===//
/// ARMGNULDBackend - linker backend of ARM target of GNU ELF format
///
class ARMGNULDBackend : public GNULDBackend {
public:
  // max branch offsets for ARM, THUMB, and THUMB2
  // @ref gold/arm.cc:99
  static const int32_t ARM_MAX_FWD_BRANCH_OFFSET = ((((1 << 23) - 1) << 2) + 8);
  static const int32_t ARM_MAX_BWD_BRANCH_OFFSET = ((-((1 << 23) << 2)) + 8);

  enum VENEER_TYPE { VENEER_ABS, VENEER_PIC, VENEER_MOV, VENEER_THUMB1 };

public:
  ARMGNULDBackend(LinkerConfig &Config, Module &LinkModule, TargetInfo *Info);
  ~ARMGNULDBackend() override;

public:
  typedef std::vector<llvm::ELF::Elf32_Dyn *> ELF32DynList;

public:
  /// initTargetSections - initialize target dependent sections in output.
  void initTargetSections(ObjectBuilder &Builder) override;

  /// Create dynamic input sections in an input file.
  void initDynamicSections(InputFile &) override;

  /// initTargetSymbols - initialize target dependent symbols in output.
  void initTargetSymbols() override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }

  uint64_t getTCBSize() const override { return 8; }

  //  -----  relaxation  -----  //
  /// initBRIslandFactory - initialize the branch island factory for relaxation
  bool initBRIslandFactory() override;

  /// initStubFactory - initialize the stub factory for relaxation
  bool initStubFactory() override;

  /// doPreLayout - Backend can do any needed modification before layout
  void doPreLayout() override;

  /// doPostLayout -Backend can do any needed modification after layout
  void doPostLayout() override;

  void reserveTargetDynamicEntries() override;
  void applyTargetDynamicEntries() override;

  eld::Expected<uint64_t> emitSection(ELFSection *RelocSection,
                                      MemoryRegion &Region) const override;

  /// getTargetSectionOrder - compute the layout order of ARM target sections
  unsigned int
  getTargetSectionOrder(const ELFSection &SectionHeader) const override;

  bool finalizeScanRelocations() override;

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  bool DoesOverrideMerge(ELFSection *RelocSection) const override;

  /// mergeSection - merge target dependent sections
  ELFSection *mergeSection(ELFSection *RelocSection) override;

  /// readSection - read target dependent sections
  bool readSection(InputFile &LinkInput, ELFSection *S) override;

  /// setUpReachedSectionsForGC - set the reference from section XXX to
  /// .ARM.exidx.XXX to make sure GC correctly handle section exidx
  void setUpReachedSectionsForGC(GarbageCollection::SectionReachedListMap
                                     &SectReachedListMap) const override;

  void initSegmentFromLinkerScript(ELFSegment *Segment) override;

  int getNumReservedSegments() const override;

  /// LTO Flow Setup
  bool ltoCallExternalAssembler(const std::string &Input,
                                std::string RelocModel,
                                const std::string &Output) override;

  uint64_t getSectLink(const ELFSection *S) const override;

  Relocation::Type getCopyRelType() const override;

  // ---  GOT Support ------
  ARMGOT *createGOT(GOT::GOTType T, ResolveInfo *Sym, bool SkipPLTRef = false);

  void recordGOT(ResolveInfo *, ARMGOT *);

  void recordGOTPLT(ResolveInfo *, ARMGOT *);

  ARMGOT *findEntryInGOT(ResolveInfo *) const;

  // ---  PLT Support ------
  ARMPLT *createPLT(ResolveInfo *Sym, bool IsIRelative = false);

  void recordPLT(ResolveInfo *, ARMPLT *);

  ARMPLT *findEntryInPLT(ResolveInfo *) const;

  int64_t getPLTAddr(ResolveInfo *Info) const override;

  bool hasSymInfo(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_ARM_IRELATIVE)
      return false;
    if (X->getType() == llvm::ELF::R_ARM_RELATIVE)
      return false;
    // Local-dynamic TLS identifies the current module with symbol index zero.
    if (X->getType() == llvm::ELF::R_ARM_TLS_DTPMOD32 && !X->getSymInfo())
      return false;
    if (X->getSymInfo() && X->getSymInfo()->getBinding() == ResolveInfo::Local)
      return false;
    return true;
  }

  DynRelocType getDynRelocType(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_ARM_GLOB_DAT)
      return DynRelocType::GLOB_DAT;
    if (X->getType() == llvm::ELF::R_ARM_JUMP_SLOT)
      return DynRelocType::JMP_SLOT;
    if (X->getType() == llvm::ELF::R_ARM_ABS32)
      return DynRelocType::WORD_DEPOSIT;
    if (X->getType() == llvm::ELF::R_ARM_RELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_ARM_IRELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_ARM_TLS_DTPMOD32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPMOD_LOCAL;
      return DynRelocType::DTPMOD_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_ARM_TLS_DTPOFF32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPREL_LOCAL;
      return DynRelocType::DTPREL_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_ARM_TLS_TPOFF32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TPREL_LOCAL;
      return DynRelocType::TPREL_GLOBAL;
    }
    return DynRelocType::DEFAULT;
  }

  void setSBRELSegment(ELFSegment *E) { SBRELSegment = E; }

  ELFSegment *getSBRELSegment() const { return SBRELSegment; }

  virtual void finalizeBeforeWrite() override;

  void defineGOTSymbol(Fragment &F);

  void mayBeRelax(int Pass, bool &Finished) override;

  /// initTargetStubs
  bool initTargetStubs() override;

  /// getRelEntrySize - the size in BYTE of rel type relocation
  size_t getRelEntrySize() override { return 8; }

  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override {
    assert(0 && "ARM backend with Rela type relocation\n");
    return 12;
  }

  /// doCreateProgramHdrs - backend can implement this function to create the
  /// target-dependent segments
  virtual void doCreateProgramHdrs() override;

  /// Sort ARM.EXIDX and merge duplicate table entries.
  bool sortEXIDX();

  bool updateTargetSections() override;

  /// Add Target specific segments.
  void addTargetSpecificSegments() override;

  Stub *getBranchIslandStub(Relocation *Reloc,
                            int64_t TargetValue) const override;

  bool canRewriteToBLX() const;

  bool isMicroController() const;

  bool isJ1J2BranchEncoding() const;

  bool canUseMovTMovW() const;

  void initializeAttributes() override;

  bool handleRelocation(ELFSection *Section, Relocation::Type Type,
                        LDSymbol &Sym, uint32_t Offset,
                        Relocation::Address Addend) override;

  std::size_t PLTEntriesCount() const override { return PLTEntries.size(); }

  std::size_t GOTEntriesCount() const override { return GOTEntries.size(); }

  void setDefaultConfigs() override;

private:
  /// Derives the output float ABI e_flags bits from the merged
  /// Tag_ABI_VFP_args build attribute.
  void updateFloatABIFlag();

  void createAttributeSection(uint32_t Flag, uint32_t Align);

  ELFSection *getARMAttributeSection() const { return ARMAttributeSection; }
  void setARMAttributeSection(ELFSection *Section) {
    ARMAttributeSection = Section;
  }

  ELFSection *getEXIDXSection() const { return EXIDXSection; }
  void setEXIDXSection(ELFSection *Section) { EXIDXSection = Section; }

private:
  Relocator *TargetRelocator = nullptr;

  LDSymbol *EXIDXStartSymbol = nullptr;
  LDSymbol *EXIDXEndSymbol = nullptr;

  //     variable name           :  ELF
  ELFSection *EXIDXSection = nullptr; // .ARM.exidx
  LDSymbol *RWPIBaseSymbol = nullptr; // _RWPI_BASE__
  ELFSegment *SBRELSegment = nullptr; // SBREL segment.
  /// ARM Attribute Section
  ELFSection *ARMAttributeSection = nullptr;
  /// ARM Attribute Fragment
  ARMAttributeFragment *AttributeFragment = nullptr;
  /// Maps each .ARM.exidx input section to its EXIDXFragment.  Populated in
  /// readSection; used by handleRelocation and sortEXIDX.
  llvm::DenseMap<ELFSection *, EXIDXFragment *> ExidxFragments;
  ELFSection *EXIDXSentinelSection = nullptr;
  EXIDXSentinelFragment *SentinelFrag = nullptr;
  ELFSection *EXIDXLastLinkedSection = nullptr;
  llvm::DenseMap<ResolveInfo *, ARMGOT *> GOTEntries;
  llvm::DenseMap<ResolveInfo *, ARMGOT *> GOTPLTEntries;
  llvm::DenseMap<ResolveInfo *, ARMPLT *> PLTEntries;
};
} // namespace eld

#endif
