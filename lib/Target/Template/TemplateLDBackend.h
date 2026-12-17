//===- TemplateLDBackend.h-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
// Refer to eld/Target/GNULDBackend.h for additional hooks.
//===----------------------------------------------------------------------===//
#ifndef TEMPLATE_LDBACKEND_H
#define TEMPLATE_LDBACKEND_H

#include "TemplateGOT.h"
#include "TemplatePLT.h"
#include "eld/Target/GNULDBackend.h"

namespace eld {

class LinkerConfig;
class TemplateInfo;

//===----------------------------------------------------------------------===//
/// TemplateLDBackend - linker backend of Template target of GNU ELF format
///
class TemplateLDBackend : public GNULDBackend {
public:
  TemplateLDBackend(LinkerConfig &Config, Module &module,
                    TemplateInfo *targetInfo);

  ~TemplateLDBackend();

  /// finalizeTargetSymbols - finalize the symbol value
  bool finalizeTargetSymbols() override;

  /// getRelocator - return relocator.
  Relocator *getRelocator() const override;

  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }

  // Currently unused for this target.
  uint64_t getTCBSize() const override { return 0; }

  void computeTPToExecutableTLSBlockOffset() override {}

  /// getTargetSectionOrder - compute the layout order of target section
  unsigned int getTargetSectionOrder(const ELFSection &section) const override;

  /// initRelocator - create and initialize Relocator.
  bool initRelocator() override;

  void initTargetSections(ObjectBuilder &builder) override;

  void initTargetSymbols() override;

  void initializeAttributes() override;

  // ---  GOT Support ------
  TemplateGOT *createGOT(GOT::GOTType T, ResolveInfo *sym);

  void recordGOT(ResolveInfo *, TemplateGOT *);

  void recordGOTPLT(ResolveInfo *, TemplateGOT *);

  // ---------------------  PLT Support ---------------------------
  TemplatePLT *createPLT(ResolveInfo *sym);

  void recordPLT(ResolveInfo *, TemplatePLT *);

  TemplatePLT *findEntryInPLT(ResolveInfo *) const;

  TemplateGOT *findEntryInGOT(ResolveInfo *) const;

  // ---------------------  Dynamic relocation support ------------

private:
  /// getRelEntrySize - the size in BYTE of rela type relocation
  size_t getRelEntrySize() override { return 0; }

  /// getRelaEntrySize - the size in BYTE of rela type relocation
  size_t getRelaEntrySize() override { return 0; }

  uint64_t maxBranchOffset() override { return 0; }

public:
  Stub *getBranchIslandStub(Relocation *reloc,
                            int64_t targetValue) const override;

  std::size_t PLTEntriesCount() const override { return pltMap.size(); }

  std::size_t GOTEntriesCount() const override { return gotMap.size(); }

private:
  Relocator *relocator = nullptr;
  llvm::DenseMap<ResolveInfo *, TemplateGOT *> gotMap;
  llvm::DenseMap<ResolveInfo *, TemplateGOT *> gotPltMap;
  llvm::DenseMap<ResolveInfo *, TemplatePLT *> pltMap;
};
} // namespace eld

#endif
