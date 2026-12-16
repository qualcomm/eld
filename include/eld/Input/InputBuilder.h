//===- InputBuilder.h------------------------------------------------------===//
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
#ifndef ELD_INPUT_INPUTBUILDER_H
#define ELD_INPUT_INPUTBUILDER_H

#include "eld/Input/Input.h"
#include "eld/Input/InputAction.h"
#include "eld/Input/InputTree.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/MemoryArea.h"
#include "llvm/ADT/StringSet.h"
#include <cstdint>
#include <string>
#include <vector>

namespace eld {

class LinkerConfig;
class AttrConstraint;
class DiagnosticEngine;

/** \class InputBuilder
 *  \brief InputBuilder recieves InputActions and build the InputTree.
 *
 *  InputBuilder build input tree and inputs.
 */
class InputBuilder {
private:
  InputBuilder() = delete;

public:
  typedef std::vector<Node *>::const_iterator InputIteratorT;

  explicit InputBuilder(const LinkerConfig &PConfig);

  explicit InputBuilder(const LinkerConfig &PConfig, const Attribute &Attr);

  virtual ~InputBuilder();

  // -----  input operations  ----- //
  Input *createInput(const std::string PName,
                     Input::InputType T = Input::Default);

  Input *createDeferredInput(const std::string &PName, Input::InputType T);

  Input *createInputNode(std::string Name, bool IsSpecial = false);

  bool setMemory(Input &PInput, void *PMemBuffer, size_t PSize);

  void enterGroup();

  void exitGroup();

  void enterLib(bool IsThin = false);

  void exitLib();

  void makeBStatic();

  Attribute &getAttributes() { return Attr; }

  std::vector<Node *> const &getInputs() { return Tree; }

  std::vector<Node *> &getTree() { return Tree; }

  DiagnosticEngine *getDiagEngine() const;

  const LinkerConfig &getLinkerConfig() const { return Config; }

  // Push/pop current attribute state
  void pushState();

  void popState();

private:
  std::vector<Node *> Tree;
  Attribute Attr;
  const LinkerConfig &Config;
  std::vector<Attribute> AttrStack;
  uint64_t NextLibId = 0;
};

} // end of namespace eld

#endif
