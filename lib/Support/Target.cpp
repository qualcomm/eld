//===- Target.cpp----------------------------------------------------------===//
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

#include "eld/Support/Target.h"
#include "eld/Config/LinkerConfig.h"
#include "llvm/TargetParser/Triple.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// Target
//===----------------------------------------------------------------------===//
Target::Target() = default;

/// emulate - given MCLinker default values for the other aspects of the
/// target system.
bool Target::emulate(LinkerScript &script, LinkerConfig &config) const {
  if (nullptr == EmulationFn)
    return false;
  if (!config.getTargetOptions().hasArch())
    config.getTargetOptions().setArch(std::string(Name));
  return EmulationFn(script, config);
}

/// createLDBackend - create target-specific LDBackend
GNULDBackend *Target::createLDBackend(LinkerConfig &config,
                                      Module &module) const {
  if (nullptr == GNULDBackendCtorFn)
    return nullptr;
  return GNULDBackendCtorFn(config, module);
}
