//===- ICF.h---------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_CORE_ICF_H
#define ELD_CORE_ICF_H

#include "eld/Core/Module.h"

namespace eld {
class LinkerConfig;

/// The initial identical code folding pass. It intentionally accepts only
/// relocation-free sections for now. Candidates are grouped by content hash
/// before full identity comparison; the first matching input section remains
/// the canonical representative. Relocation equivalence support will be added
/// later.
class ICF {
public:
  ICF(Module &Module, LinkerConfig &Config)
      : LinkModule(Module), LinkConfig(Config) {}
  void run();

private:
  Module &LinkModule;
  LinkerConfig &LinkConfig;
};
} // namespace eld

#endif
