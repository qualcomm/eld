//===- TemplateRelocator.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#include "TemplateRelocator.h"
#include "TemplateLLVMExtern.h"
#include "TemplateRelocationFunctions.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/Resolver.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/DataTypes.h"

using namespace eld;

//===--------------------------------------------------------------------===//
// TemplateRelocator
//===--------------------------------------------------------------------===//
TemplateRelocator::TemplateRelocator(TemplateLDBackend &pParent,
                                     LinkerConfig &pConfig, Module &pModule)
    : Relocator(pConfig, pModule), m_Target(pParent) {
  // Mark force verify bit for specified relocations
  if (this->getModule().getPrinter()->verifyReloc() &&
      getConfig().getOptions().getVerifyRelocList().size()) {
    auto &list = getConfig().getOptions().getVerifyRelocList();
    for (auto &i : RelocDesc) {
      auto RelocInfo = llvm::Template::Relocs[i.type];
      if (list.find(RelocInfo.Name) != list.end())
        i.forceVerify = true;
    }
  }
}

Relocator::Result TemplateRelocator::applyRelocation(Relocation &pRelocation) {
  Relocation::Type type = pRelocation.getType();

  ResolveInfo *symInfo = pRelocation.getSymInfo();

  if (symInfo) {
    LDSymbol *outSymbol = symInfo->getOutputSymbol();
    if (outSymbol && outSymbol->hasFragRef()) {
      ELFSection *S =
          outSymbol->getFragRef()->getFragment()->getOwningSection();
      if (S->isDiscard() ||
          (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> relocGuard(TargetRelocationMutex);
        issueUndefRef(pRelocation, *S->getInputFile(), S);
        return Relocator::OK;
      }
    }
  }

  // apply the relocation
  return RelocDesc[type].func(pRelocation, *this, RelocDesc[type]);
}

const char *TemplateRelocator::getName(Relocation::Type pType) const {
  return "";
}

void TemplateRelocator::scanDeferredRelocation(InputFile &Input,
                                               Relocation &Reloc,
                                               ELFSection &Section,
                                               CopyRelocs &CopyRelocSet) {
  eld::IRBuilder &Linker = *getModule().getIRBuilder();
  if (Reloc.getSymInfo()->isLocal())
    scanLocalReloc(Input, Reloc, Linker, Section);
  else
    scanGlobalReloc(Input, Reloc, Linker, Section);
}

Relocation::Size TemplateRelocator::getSize(Relocation::Type pType) const {
  return 0;
}

void TemplateRelocator::scanLocalReloc(InputFile &pInput, Relocation &pReloc,
                                       eld::IRBuilder &pBuilder,
                                       ELFSection &pSection) {}

void TemplateRelocator::scanGlobalReloc(InputFile &pInput, Relocation &pReloc,
                                        eld::IRBuilder &pBuilder,
                                        ELFSection &pSection) {}

void TemplateRelocator::partialScanRelocation(Relocation &pReloc,
                                              const ELFSection &pSection) {
  pReloc.updateAddend(this->getModule(), getConfig());

  // if we meet a section symbol
  if (pReloc.getSymInfo()->getType() == ResolveInfo::Section) {
    LDSymbol *input_sym = pReloc.getSymInfo()->getOutputSymbol();

    // 1. update the relocation target offset
    assert(input_sym->hasFragRef());
    // 2. get the output ELFSection which the symbol defined in
    ELFSection *out_sect = input_sym->getFragRef()->getOutputELFSection();

    ResolveInfo *sym_info = this->getModule().getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    pReloc.setSymInfo(sym_info);
  }
}

uint32_t TemplateRelocator::getNumRelocs() const { return TEMPLATE_MAXRELOCS; }

//=========================================//
// Relocation Verifier
//=========================================//
template <typename T>
Relocator::Result
VerifyRelocAsNeededHelper(Relocation &pReloc, T Result,
                          const RelocationDescription &pRelocDesc) {
  Relocator::Result R = Relocator::OK;
  return R;
}

Relocator::Result ApplyReloc(Relocation &pReloc, uint32_t Result,
                             const RelocationDescription &pRelocDesc) {

  // Verify the Relocation.
  Relocator::Result R = Relocator::OK;
  return R;
}

//=========================================//
// Each relocation function implementation //
//=========================================//

TemplateRelocator::Result applyNone(Relocation &pReloc,
                                    TemplateRelocator &pParent,
                                    RelocationDescription &pRelocDesc) {
  return TemplateRelocator::OK;
}

Relocator::Result unsupported(Relocation &pReloc, TemplateRelocator &pParent,
                              RelocationDescription &pRelocDesc) {
  return TemplateRelocator::Unsupport;
}
