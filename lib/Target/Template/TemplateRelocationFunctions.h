//===- TemplateRelocationFunctions.h---------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
#ifndef TEMPLATE_RELOCATION_FUNCTIONS_H
#define TEMPLATE_RELOCATION_FUNCTIONS_H

#include "TemplateLLVMExtern.h"
#include "TemplateRelocator.h"

namespace eld {

class Relocation;

struct RelocationDescription;

TemplateRelocator::Result applyNone(Relocation &Reloc,
                                    TemplateRelocator &Parent,
                                    RelocationDescription &RelocDesc);
TemplateRelocator::Result unsupported(Relocation &Reloc,
                                      TemplateRelocator &Parent,
                                      RelocationDescription &RelocDesc);

typedef Relocator::Result (*ApplyFunctionType)(eld::Relocation &Reloc,
                                               eld::TemplateRelocator &Parent,
                                               RelocationDescription &Desc);

struct RelocationDescription {
  // The application function for the relocation.
  const ApplyFunctionType Apply;
  // The Relocation type, this is just kept for convenience when writing new
  // handlers for relocations.
  const unsigned int Type;
  // If the user specified, the relocation to be force verified, the relocation
  // is verified for alignment, truncation errors(only for relocations that take
  // in non signed values, signed values are bound to exceed the number of
  // bits).
  bool ForceVerify;
};

struct RelocationDescription RelocDesc[1] = {
    {}
    /* {  Apply =        &applyNone
            ,  Type =         llvm::ELF::
            ,  ForceVerify =  false
    } */
};

#define TEMPLATE_MAXRELOCS (/*llvm::ELF::R_LAST_RELOC + 1*/ 0)

} // namespace eld

#endif // TEMPLATE_RELOCATION_FUNCTIONS_H
