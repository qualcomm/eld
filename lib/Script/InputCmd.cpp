//===- InputCmd.cpp--------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Script/InputCmd.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Input/InputBuilder.h"
#include "eld/Input/InputTree.h"
#include "eld/Input/LinkerScriptFile.h"
#include "eld/Script/InputToken.h"
#include "eld/Script/StringList.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/Path.h"
#include "llvm/Support/Casting.h"
#include <vector>

using namespace eld;

//===----------------------------------------------------------------------===//
// InputCmd
//===----------------------------------------------------------------------===//
InputCmd::InputCmd(const LinkerConfig &Config, StringList &Inputs,
                   const Attribute &Attrs, ScriptFile &Script)
    : ScriptCommand(ScriptCommand::INPUT), InputList(Inputs),
      Builder(Config, Attrs), SourceScript(Script) {}

void InputCmd::dump(llvm::raw_ostream &Outs) const {
  Outs << "INPUT(";
  bool Prev = false, Cur = false;
  bool HasInput = false;
  for (auto *Entry : InputList.getTokenRange()) {
    InputToken *Input = llvm::cast<InputToken>(Entry);
    Cur = Input->getAsNeeded();
    if (!Prev && Cur)
      Outs << "AS_NEEDED(";
    else if (Prev && !Cur)
      Outs << ")";
    if (HasInput)
      Outs << " ";
    if (Input->getType() == InputToken::NameSpec)
      Outs << "-l";
    Outs << Input->getName();
    HasInput = true;
    Prev = Cur;
  }

  if (!InputList.empty() && Prev)
    Outs << ")";

  Outs << ")\n";
}

eld::Expected<void> InputCmd::activate(Module &CurModule,
                                       LinkerConfig &Config) {
  // Prefer ScriptCommand context (handles included scripts).
  InputFile *ParentScriptFile = &SourceScript.getLinkerScriptFile();

  for (auto *Entry : InputList.getTokenRange()) {
    InputToken *Token = llvm::cast<InputToken>(Entry);
    Token = SourceScript.findResolvedFilename(Token);
    if (Token->getAsNeeded())
      Builder.getAttributes().setAsNeeded();
    else
      Builder.getAttributes().unsetAsNeeded();
    switch (Token->getType()) {
    case InputToken::File: {
      Input *DeferredInput =
          Builder.createDeferredInput(Token->getName(), Input::Script);
      DeferredInput->setParentScriptFile(ParentScriptFile);
      break;
    }
    case InputToken::NameSpec: {
      Builder.createDeferredInput(Token->getName(), Input::Namespec);
      break;
    }
    default:
      break;
    }
  }

  // Add all inputs that were read from the script to the input itself.
  for (auto &Node : Builder.getTree())
    SourceScript.getLinkerScriptFile().addNode(Node);

  Builder.getTree().clear();
  return eld::Expected<void>();
}
