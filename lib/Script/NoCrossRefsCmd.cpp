//===- NoCrossRefsCmd.cpp--------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/NoCrossRefsCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/NamePool.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// NoCrossRefsCmd
//===----------------------------------------------------------------------===//
NoCrossRefsCmd::NoCrossRefsCmd(const StringList &SectionNames, size_t GroupId)
    : ScriptCommand(ScriptCommand::NOCROSSREFS), SectionNames(SectionNames),
      GroupId(GroupId) {}

void NoCrossRefsCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "NOCROSSREFS(";
  bool IsFirst = true;
  for (const StrToken *SectionName : SectionNames.getTokenRange()) {
    if (IsFirst)
      IsFirst = false;
    else
      Outs << ", ";
    Outs << SectionName->getName();
  }
  Outs << ");\n";
}

eld::Expected<void> NoCrossRefsCmd::activate(Module &CurModule,
                                             LinkerConfig &) {
  auto &NonRefSections = CurModule.getNonRefSections();
  for (const StrToken *SectionName : SectionNames.getTokenRange())
    NonRefSections.emplace(SectionName->getName(), GroupId);
  return eld::Expected<void>();
}
