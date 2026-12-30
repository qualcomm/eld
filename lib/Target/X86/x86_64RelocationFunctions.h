//===- x86_64RelocationFunctions.h-----------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
#ifndef X86_64_RELOCATION_FUNCTIONS_H
#define X86_64_RELOCATION_FUNCTIONS_H

#include "x86_64LLVMExtern.h"
#include "x86_64Relocator.h"

namespace eld {
namespace x86_64 {

// Signature shared by every x86-64 relocation handler.
using RelocationHandler = Relocator::Result (*)(Relocation &Reloc,
                                                x86_64Relocator &Parent);

Relocator::Result none(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocAbs(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocPCRel(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocPLT32(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocGOTRelative(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocTPOFF(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result relocDTPOFF(Relocation &Reloc, x86_64Relocator &Parent);
Relocator::Result unsupported(Relocation &Reloc, x86_64Relocator &Parent);

struct RelocationDescriptor {
  const char *Name = "";
  uint32_t Size = 0; // Field width in bits. 0 for unsupported relocations.
  bool VerifyRange = false;
  bool IsSigned = false;
  RelocationHandler Handler = &unsupported;
  bool ForceVerify = false;
};

} // namespace x86_64
} // namespace eld

#endif // X86_64_RELOCATION_FUNCTIONS_H
