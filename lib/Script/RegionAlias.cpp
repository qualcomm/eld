//===- RegionAlias.cpp-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/RegionAlias.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// RegionAlias
//===----------------------------------------------------------------------===//
RegionAlias::RegionAlias(const StrToken &AliasToken,
                         const StrToken &RegionToken)
    : ScriptCommand(ScriptCommand::REGION_ALIAS), AliasToken(AliasToken),
      RegionToken(RegionToken) {}

void RegionAlias::dump(llvm::raw_ostream &Outs) const {
  Outs << "REGION_ALIAS";
  Outs << "(";
  Outs << "\"" << AliasToken.getName() << "\"";
  Outs << ",";
  Outs << "\"" << RegionToken.getName() << "\"";
  Outs << ")";
  Outs << "\n";
}

eld::Expected<void> RegionAlias::activate(Module &CurModule, LinkerConfig &) {
  LinkerScript &Script = CurModule.getLinkerScript();
  const std::string &AliasName = AliasToken.getName();
  const std::string &RegionName = RegionToken.getName();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(
      Script.insertRegionAlias(AliasName, getContext()));
  auto Region = Script.getMemoryRegionForRegionAlias(RegionName, getContext());
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(Region);
  auto ExistingRegion = Script.getMemoryRegion(AliasName, getContext());
  if (ExistingRegion) {
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::error_alias_already_is_memory_region, {AliasName, getContext()}));
  }
  Script.addMemoryRegion(AliasName, Region.value());
  return eld::Expected<void>();
}
