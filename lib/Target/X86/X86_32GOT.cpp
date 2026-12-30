//===- X86_32GOT.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "X86_32GOT.h"
#include "eld/Readers/ELFSection.h"
#include <cstring>

using namespace eld;

X86_32GOTPLT0 *X86_32GOTPLT0::Create(ELFSection *Output, Module *InputModule) {
  return make<X86_32GOTPLT0>(Output, InputModule);
}

llvm::ArrayRef<uint8_t> X86_32GOTPLT0::getContent(const GNULDBackend *) const {
  std::memset(EntryBytes, 0, sizeof(EntryBytes));
  if (LinkModule) {
    if (ELFSection *Dynamic = LinkModule->getSection(".dynamic")) {
      const uint32_t DynamicAddress = static_cast<uint32_t>(Dynamic->getAddr());
      std::memcpy(EntryBytes, &DynamicAddress, sizeof(DynamicAddress));
    }
  }
  return llvm::ArrayRef(EntryBytes);
}
