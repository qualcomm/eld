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
TemplateRelocator::TemplateRelocator(TemplateLDBackend &Backend,
                                     LinkerConfig &Config, Module &LinkModule)
    : Relocator(Config, LinkModule), TargetBackend(Backend) {
  // Mark force verify bit for specified relocations
  if (this->getModule().getPrinter()->verifyReloc() &&
      getConfig().getOptions().getVerifyRelocList().size()) {
    auto &list = getConfig().getOptions().getVerifyRelocList();
    for (auto &i : RelocDesc) {
      auto RelocInfo = llvm::Template::Relocs[i.Type];
      if (list.find(RelocInfo.Name) != list.end())
        i.ForceVerify = true;
    }
  }
}

Relocator::Result TemplateRelocator::applyRelocation(Relocation &relocation) {
  Relocation::Type type = relocation.getType();

  ResolveInfo *symInfo = relocation.getSymInfo();

  if (symInfo) {
    LDSymbol *outSymbol = symInfo->getOutputSymbol();
    if (outSymbol && outSymbol->hasFragRef()) {
      ELFSection *S =
          outSymbol->getFragRef()->getFragment()->getOwningSection();
      if (S->isDiscard() ||
          (S->getOutputSection() && S->getOutputSection()->isDiscard())) {
        std::lock_guard<std::mutex> relocGuard(TargetRelocationMutex);
        issueUndefRef(relocation, *S->getInputFile(), S);
        return Relocator::OK;
      }
    }
  }

  // apply the relocation
  return RelocDesc[type].Apply(relocation, *this, RelocDesc[type]);
}

const char *TemplateRelocator::getName(Relocation::Type type) const {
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

Relocation::Size TemplateRelocator::getSize(Relocation::Type type) const {
  return 0;
}

void TemplateRelocator::scanLocalReloc(InputFile &input, Relocation &reloc,
                                       eld::IRBuilder &builder,
                                       ELFSection &section) {}

void TemplateRelocator::scanGlobalReloc(InputFile &input, Relocation &reloc,
                                        eld::IRBuilder &builder,
                                        ELFSection &section) {}

void TemplateRelocator::partialScanRelocation(Relocation &reloc,
                                              const ELFSection &section) {
  reloc.updateAddend(this->getModule(), getConfig());

  // if we meet a section symbol
  if (reloc.getSymInfo()->getType() == ResolveInfo::Section) {
    LDSymbol *input_sym = reloc.getSymInfo()->getOutputSymbol();

    // 1. update the relocation target offset
    assert(input_sym->hasFragRef());
    // 2. get the output ELFSection which the symbol defined in
    ELFSection *out_sect = input_sym->getFragRef()->getOutputELFSection();

    ResolveInfo *sym_info = this->getModule().getSectionSymbol(out_sect);
    // set relocation target symbol to the output section symbol's resolveInfo
    reloc.setSymInfo(sym_info);
  }
}

uint32_t TemplateRelocator::getNumRelocs() const { return TEMPLATE_MAXRELOCS; }

//=========================================//
// Relocation Verifier
//=========================================//
template <typename T>
Relocator::Result
VerifyRelocAsNeededHelper(Relocation &reloc, T Result,
                          const RelocationDescription &relocDesc) {
  Relocator::Result R = Relocator::OK;
  return R;
}

Relocator::Result ApplyReloc(Relocation &reloc, uint32_t Result,
                             const RelocationDescription &relocDesc) {

  // Verify the Relocation.
  Relocator::Result R = Relocator::OK;
  return R;
}

//=========================================//
// Each relocation function implementation //
//=========================================//

TemplateRelocator::Result applyNone(Relocation &Reloc,
                                    TemplateRelocator &Parent,
                                    RelocationDescription &Desc) {
  return TemplateRelocator::OK;
}

Relocator::Result unsupported(Relocation &Reloc, TemplateRelocator &Parent,
                              RelocationDescription &Desc) {
  return TemplateRelocator::Unsupport;
}
