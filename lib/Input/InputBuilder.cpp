//===- InputBuilder.cpp----------------------------------------------------===//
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

#include "eld/Input/InputBuilder.h"
#include "eld/Config/Config.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/Path.h"

using namespace eld;

InputBuilder::InputBuilder(const LinkerConfig &LinkConfig)
    : Config(LinkConfig) {}

InputBuilder::InputBuilder(const LinkerConfig &LinkConfig,
                           const Attribute &Attributes)
    : Attributes(Attributes), Config(LinkConfig) {}

InputBuilder::~InputBuilder() = default;

Input *InputBuilder::createInput(const std::string Name,
                                 Input::InputType Type) {
  return make<Input>(Name, Attributes, Config.getDiagEngine(), Type);
}

Input *InputBuilder::createInputNode(std::string Name, bool IsSpecial) {
  Input *NewInput = createInput(Name);
  Tree.push_back(make<FileNode>(NewInput));
  return NewInput;
}

Input *InputBuilder::createDeferredInput(const std::string &Namespec,
                                         Input::InputType Type) {
  Input *NewInput = createInput(Namespec, Type);
  Tree.push_back(make<FileNode>(NewInput));
  return NewInput;
}

void InputBuilder::enterGroup() { Tree.push_back(make<GroupStart>()); }

void InputBuilder::exitGroup() { Tree.push_back(make<GroupEnd>()); }

void InputBuilder::enterLib(bool IsThin) {
  Tree.push_back(make<LibStart>(Attributes, IsThin, ++NextLibId));
}

void InputBuilder::exitLib() { Tree.push_back(make<LibEnd>()); }

bool InputBuilder::setMemory(Input &TargetInput, void *Buffer, size_t Size) {
  MemoryArea *MemoryCopy = MemoryArea::CreateCopy(
      llvm::StringRef(static_cast<const char *>(Buffer), Size));
  TargetInput.setMemArea(MemoryCopy);
  return true;
}

void InputBuilder::makeBStatic() { getAttributes().setStatic(); }

DiagnosticEngine *InputBuilder::getDiagEngine() const {
  return Config.getDiagEngine();
}

void InputBuilder::pushState() { AttributeStack.push_back(Attributes); }

void InputBuilder::popState() {
  if (!AttributeStack.empty()) {
    Attributes = AttributeStack.back();
    AttributeStack.pop_back();
  }
}
