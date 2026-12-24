//===- ExternCmd.cpp-------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/ExternCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/FragmentRef.h"
#include "eld/Script/ScriptSymbol.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/NamePool.h"
#include "llvm/Support/Casting.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ExternCmd
//===----------------------------------------------------------------------===//
ExternCmd::ExternCmd(StringList &ExternSymbols)
    : ScriptCommand(ScriptCommand::EXTERN), ExternSymbols(ExternSymbols) {}

void ExternCmd::dump(llvm::raw_ostream &Outs) const {
  for (const StrToken *Token : getExternList().getTokenRange())
    Outs << "EXTERN(" << Token->getName() << ")"
         << "\n";
}

eld::Expected<void> ExternCmd::activate(Module &CurModule,
                                        LinkerConfig &Config) {
  InputFile *ExternInput =
      CurModule.getInternalInput(Module::InternalInputType::ExternList);
  auto *IRBuilder = CurModule.getIRBuilder();
  for (StrToken *Token : getExternList().getTokenRange()) {
    std::string Name = Token->getName();
    LDSymbol *Symbol =
        IRBuilder->addSymbol<IRBuilder::SymbolDefinePolicy::Force,
                             IRBuilder::SymbolResolvePolicy::Resolve>(
            ExternInput, Name, ResolveInfo::Type::NoType,
            ResolveInfo::Desc::Undefined, ResolveInfo::Binding::Global,
            /*Size=*/0, /*Value=*/0,
            /*CurFragmentRef=*/FragmentRef::null(),
            ResolveInfo::Visibility::Default,
            /*postLTOPhase=*/false, /*IsBitcode=*/false);
    Config.getOptions().getUndefSymList().emplace_back(
        eld::make<StrToken>(Name));
    ScriptSymbol *ScriptSym = llvm::dyn_cast_or_null<ScriptSymbol>(Token);
    if (ScriptSym) {
      eld::Expected<void> Result = ScriptSym->activate();
      if (!Result)
        return Result;
      ScriptSym->addResolveInfoToContainer(Symbol->getResolveInfo());
      SymbolContainers.push_back(ScriptSym->getSymbolContainer());
    }
  }
  return eld::Expected<void>();
}
