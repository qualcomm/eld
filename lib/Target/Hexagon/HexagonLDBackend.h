//===- HexagonLDBackend.h--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef HEXAGON_LDBACKEND_H
#define HEXAGON_LDBACKEND_H

#include "HexagonAttributeFragment.h"
#include "HexagonGOT.h"
#include "HexagonPLT.h"
#include "HexagonTLSStub.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/Target/GNULDBackend.h"

namespace eld {

enum {
  DT_HEXAGON_SYMSZ = 0x70000000,
  DT_HEXAGON_VER = 0x70000001,
  DT_HEXAGON_PLT = 0x70000002
};

class LinkerConfig;
class HexagonInfo;

//===----------------------------------------------------------------------===//
/// HexagonLDBackend - linker backend of Hexagon target of GNU ELF format
///
class HexagonLDBackend : public GNULDBackend {
public:
  HexagonLDBackend(LinkerConfig &Config, Module &LinkModule, HexagonInfo *Info);

  uint32_t machine() const;

  void initializeAttributes() override;

  bool finalizeScanRelocations() override;

  /// preLayout - Backend can do any needed modification before layout
  void doPreLayout() override;

  bool allocateCommonSymbols() override;

  /// postLayout - Backend can do any needed modification after layout
  void doPostLayout() override;

  /// postProcessing - Backend can do any needed modification in the final stage
  eld::Expected<void>
  postProcessing(llvm::FileOutputBuffer &OutputSection) override;

  void reserveTargetDynamicEntries() override;
  void applyTargetDynamicEntries() override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantII; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}

  ResolveInfo::Desc getSymDesc(uint32_t Shndx) const override {
    if (Shndx >= llvm::ELF::SHN_HEXAGON_SCOMMON &&
        Shndx <= llvm::ELF::SHN_HEXAGON_SCOMMON_8)
      return ResolveInfo::Common;
    return ResolveInfo::NoneDesc;
  }

  std::optional<bool>
  shouldProcessSectionForGC(const ELFSection &S) const override;

  bool validateArchOpts() const override { return getInfo().initialize(); }

  void initTargetSections(ObjectBuilder &Builder) override;

  void initDynamicSections(InputFile &) override;

  void initTargetSymbols() override;

  bool initBRIslandFactory() override;

  bool initStubFactory() override;

  void mayBeRelax(int Pass, bool &Finished) override;

  bool initTargetStubs() override;

  /// getTargetSectionOrder - compute the layout order of Hexagon target section
  unsigned int getTargetSectionOrder(const ELFSection &Section) const override;

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  bool DoesOverrideMerge(ELFSection *RelocSection) const override;

  /// mergeSection - merge target dependent sections
  ELFSection *mergeSection(ELFSection *RelocSection) override;

  bool MoveSectionAndSort(ELFSection *From, ELFSection *To);

  bool SetSDataSection();

  uint32_t getGP();

  uint32_t getMsgBase() const;

  int32_t getPacketOffset(const Relocation &Reloc) const override;

  /// LTO Flow Setup
  bool ltoNeedAssembler() override;
  bool ltoCallExternalAssembler(const std::string &Input,
                                std::string RelocModel,
                                const std::string &Output) override;

  void AddLTOOptions(std::vector<std::string> &) override;

  ELFSection *getGuard() const { return GuardSection; }

  uint64_t getDefaultTombstoneValue(const Relocation *R) const override;

  void mayWarnSection(ELFSection *Sect) const override;

  Relocation::Type getCopyRelType() const override;

private:
  ELFSection *createGOTSection(InputFile &InputFile);
  ELFSection *createGOTPLTSection(InputFile &InputFile);
  ELFSection *createPLTSection(InputFile &InputFile);

  void defineGOTSymbol(Fragment &);

private:
  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelEntrySize() override { return 0; }

  /// getRelaEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override { return 12; }

  uint64_t maxBranchOffset() override { return ~(~0U << 12); }

  uint64_t getCommonSectionHash(LDSymbol *Sym) {
    int8_t MaxGPSize = getConfig().getOptions().getGPSize();
    uint32_t shndx = Sym->getSectionIndex();
    bool IsSmallData = ((shndx >= llvm::ELF::SHN_HEXAGON_SCOMMON) &&
                        (shndx <= llvm::ELF::SHN_HEXAGON_SCOMMON_8));
    if (IsSmallData) {
      switch (shndx) {
      case llvm::ELF::SHN_HEXAGON_SCOMMON_1:
        return SmallCommon1Hash;
      case llvm::ELF::SHN_HEXAGON_SCOMMON_2:
        return SmallCommon2Hash;
      case llvm::ELF::SHN_HEXAGON_SCOMMON_4:
        return SmallCommon4Hash;
      default:
        return SmallCommon8Hash;
      }
    }

    int32_t sz = Sym->getSize();

    if (MaxGPSize < sz)
      return CommonHash;

    if (sz <= 1)
      return SmallCommon1Hash;
    else if (sz <= 2)
      return SmallCommon2Hash;
    else if (sz <= 4)
      return SmallCommon4Hash;
    else if (sz <= 8)
      return SmallCommon8Hash;
    return CommonHash;
  }

  std::string getCommonSectionName(LDSymbol *Sym) {
    int8_t MaxGPSize = getConfig().getOptions().getGPSize();
    uint32_t shndx = Sym->getSectionIndex();
    bool IsSmallData = ((shndx >= llvm::ELF::SHN_HEXAGON_SCOMMON) &&
                        (shndx <= llvm::ELF::SHN_HEXAGON_SCOMMON_8));
    if (IsSmallData) {
      switch (shndx) {
      case llvm::ELF::SHN_HEXAGON_SCOMMON_1:
        return ".scommon.1";
      case llvm::ELF::SHN_HEXAGON_SCOMMON_2:
        return ".scommon.2";
      case llvm::ELF::SHN_HEXAGON_SCOMMON_4:
        return ".scommon.4";
      default:
        return ".scommon.8";
      }
    }

    int32_t sz = Sym->getSize();

    if (MaxGPSize < sz)
      return "COMMON";

    if (sz <= 1)
      return ".scommon.1";
    else if (sz <= 2)
      return ".scommon.2";
    else if (sz <= 4)
      return ".scommon.4";
    else if (sz <= 8)
      return ".scommon.8";
    return "COMMON";
  }

public:
  // ---  TLS Stubs Support ------

  HexagonTLSStub *createTLSStub(HexagonTLSStub::StubType T);

  HexagonTLSStub *findTLSStub(std::string StubName);

  void recordTLSStub(std::string StubName, HexagonTLSStub *T);

  // ---  GOT Support ------
  HexagonGOT *createGOT(GOT::GOTType T, ResolveInfo *Sym);

  void recordGOT(ResolveInfo *, HexagonGOT *);

  void recordGOTPLT(ResolveInfo *, HexagonGOT *);

  HexagonGOT *findEntryInGOT(ResolveInfo *) const;

  // ---  PLT Support ------
  HexagonPLT *createPLT(ResolveInfo *Sym);

  void recordPLT(ResolveInfo *, HexagonPLT *);

  HexagonPLT *findEntryInPLT(ResolveInfo *) const;

  bool hasSymInfo(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_HEX_RELATIVE)
      return false;
    if (X->getSymInfo() && X->getSymInfo()->getBinding() == ResolveInfo::Local)
      return false;
    return true;
  }

  DynRelocType getDynRelocType(const Relocation *X) const override {
    if (X->getType() == llvm::ELF::R_HEX_GLOB_DAT)
      return DynRelocType::GLOB_DAT;
    if (X->getType() == llvm::ELF::R_HEX_JMP_SLOT)
      return DynRelocType::JMP_SLOT;
    if (X->getType() == llvm::ELF::R_HEX_32)
      return DynRelocType::WORD_DEPOSIT;
    if (X->getType() == llvm::ELF::R_HEX_RELATIVE)
      return DynRelocType::RELATIVE;
    if (X->getType() == llvm::ELF::R_HEX_DTPMOD_32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPMOD_LOCAL;
      return DynRelocType::DTPMOD_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_HEX_DTPREL_32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::DTPREL_LOCAL;
      return DynRelocType::DTPREL_GLOBAL;
    }
    if (X->getType() == llvm::ELF::R_HEX_TPREL_32) {
      if (X->getSymInfo() &&
          X->getSymInfo()->getBinding() == ResolveInfo::Local)
        return DynRelocType::TPREL_LOCAL;
      return DynRelocType::TPREL_GLOBAL;
    }
    return DynRelocType::DEFAULT;
  }

  Stub *getBranchIslandStub(Relocation *Reloc,
                            int64_t TargetValue) const override;

  /// readSection - read target dependent sections
  bool readSection(InputFile &LinkInput, ELFSection *S) override;

  bool addSymbols() override;

  bool finalizeLayout() override;

  std::size_t PLTEntriesCount() const override { return PLTEntries.size(); }

  std::size_t GOTEntriesCount() const override { return GOTEntries.size(); }

private:
  /// SHN_HEXAGON_SCOMMON_X, then returns the corresponding small common section
  /// name
  /// '.scommon.x.SymbolName'.
  /// If a common symbol does not have a small common section index,
  /// then return a small common section name '.scommon.x.SymbolName' only if
  /// the symbol size satisfies the group optimization size constraint.
  /// Otherwise, return 'COMMON.SymbolName'
  std::string computeInternalCommonSectionName(const LDSymbol *ComSym) const;

  void createAttributeSection();

  void setOptions() override;

private:
  Relocator *TargetRelocator = nullptr;

  ELFSection *SmallDataSection = nullptr;
  ELFSection *SmallCommon1Section = nullptr;
  ELFSection *SmallCommon2Section = nullptr;
  ELFSection *SmallCommon4Section = nullptr;
  ELFSection *SmallCommon8Section = nullptr;
  ELFSection *StartSection = nullptr;
  ELFSection *GuardSection = nullptr;
  LDSymbol *SmallDataBaseSymbol = nullptr;

  // .hexagon.attributes section
  ELFSection *AttributeSection = nullptr;
  HexagonAttributeFragment *AttributeFragment = nullptr;

  LDSymbol *BSSEndSymbol;
  LDSymbol *TLSBaseSymbol = nullptr;
  LDSymbol *TLSDataEndSymbol = nullptr;
  LDSymbol *TLSEndSymbol = nullptr;

  uint64_t SmallCommon1Hash = 0;
  uint64_t SmallCommon2Hash = 0;
  uint64_t SmallCommon4Hash = 0;
  uint64_t SmallCommon8Hash = 0;
  uint64_t CommonHash = 0;
  LDSymbol *MSGBaseSymbol = nullptr;
  LDSymbol *EndOfImageSymbol = nullptr;

  llvm::DenseMap<ResolveInfo *, HexagonGOT *> GOTEntries;
  llvm::DenseMap<ResolveInfo *, HexagonGOT *> GOTPLTEntries;
  llvm::DenseMap<ResolveInfo *, HexagonPLT *> PLTEntries;
  llvm::StringMap<HexagonTLSStub *> TLSStubsByName;
  llvm::StringMap<ELFSection *> TLSStubSections;
  std::mutex Mutex;
};
} // namespace eld

#endif
