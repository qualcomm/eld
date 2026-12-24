//===- PhdrDesc.cpp--------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/PhdrDesc.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Support/Utils.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Casting.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// PhdrDesc
//===----------------------------------------------------------------------===//
PhdrDesc::PhdrDesc(const PhdrSpec &Spec)
    : ScriptCommand(ScriptCommand::PHDR_DESC), HeaderSpec(Spec) {}

void PhdrDesc::dump(llvm::raw_ostream &Outs) const {
  const PhdrSpec &Spec = getPhdrSpec();
  Outs << Spec.getName();
  Outs << " " << eld::ELFSegment::TypeToELFTypeStr(Spec.getType()).str();
  if (Spec.hasFileHdr())
    Outs << " "
         << "FILEHDR";
  if (Spec.hasPhdr())
    Outs << " "
         << "PHDRS";
  if (Spec.getAtAddress()) {
    Outs << " "
         << "AT(";
    Spec.getAtAddress()->dump(Outs);
    Outs << ")";
  }
  if (Spec.getFlags()) {
    Outs << " "
         << "FLAGS(";
    Spec.getFlags()->dump(Outs);
    Outs << ")";
  }
  Outs << ";";
  Outs << "\n";
}

eld::Expected<void> PhdrDesc::activate(Module &CurModule, LinkerConfig &) {
  const PhdrSpec &Spec = getPhdrSpec();
  if (Spec.getFlags())
    Spec.getFlags()->setContext(getContext());
  if (Spec.getAtAddress())
    Spec.getAtAddress()->setContext(getContext());
  CurModule.getScript().insertPhdrSpec(Spec);
  if (Spec.getType() == llvm::ELF::PT_PHDR)
    CurModule.getScript().sethasPTPHDR();
  return eld::Expected<void>();
}
