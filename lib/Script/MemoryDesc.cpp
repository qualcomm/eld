//===- MemoryDesc.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/MemoryDesc.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Support/Utils.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Casting.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// MemoryDesc
//===----------------------------------------------------------------------===//
MemoryDesc::MemoryDesc(const MemorySpec &Spec)
    : ScriptCommand(ScriptCommand::MEMORY_DESC), RegionSpec(Spec) {}

void MemoryDesc::dump(llvm::raw_ostream &Outs) const {
  const MemorySpec &Spec = getMemorySpec();
  Outs << Spec.getDecoratedMemoryDescriptor() << " "
       << Spec.getMemoryAttributes() << " :" << " ORIGIN = ";
  Spec.getOrigin()->dump(Outs);
  Outs << " , " << " LENGTH = ";
  Spec.getLength()->dump(Outs);
  Outs << "\n";
}

eld::Expected<void> MemoryDesc::activate(Module &CurModule, LinkerConfig &) {
  const MemorySpec &Spec = getMemorySpec();
  std::string RegionName = Spec.getMemoryDescriptor();
  if (RegionName.empty())
    return std::make_unique<plugin::DiagnosticEntry>(
        plugin::DiagnosticEntry(Diag::error_memory_region_empty, {}));
  LinkerScript &Script = CurModule.getLinkerScript();
  if (Script.insertMemoryDescriptor(RegionName))
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::error_duplicate_memory_region, {RegionName}));
  ScriptMemoryRegion *Region = eld::make<ScriptMemoryRegion>(this);
  auto ParseResult = Region->parseMemoryAttributes();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ParseResult);
  Script.addMemoryRegion(RegionName, Region);
  if (Expression *Origin = Spec.getOrigin())
    Origin->setContext(getContext());
  if (Expression *Length = Spec.getLength())
    Length->setContext(getContext());

  return eld::Expected<void>();
}
