//===- X86_32GOT.h--------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_TARGET_X86_32_GOT_H
#define ELD_TARGET_X86_32_GOT_H

#include "eld/Core/Module.h"
#include "eld/Fragment/GOT.h"

namespace eld {

class X86_32GOTPLT0 : public GOT {
public:
  X86_32GOTPLT0(ELFSection *Output, Module *InputModule)
      : GOT(GOT::GOTPLT0, Output, nullptr, 4, 12), LinkModule(InputModule) {
    if (Output)
      Output->addFragmentAndUpdateSize(this);
  }

  llvm::ArrayRef<uint8_t> getContent(const GNULDBackend *) const override;

  static X86_32GOTPLT0 *Create(ELFSection *Output, Module *InputModule);

private:
  Module *LinkModule;
  mutable uint8_t EntryBytes[12] = {};
};

} // namespace eld

#endif
