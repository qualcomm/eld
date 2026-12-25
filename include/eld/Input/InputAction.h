//===- InputAction.h-------------------------------------------------------===//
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
#ifndef ELD_INPUT_INPUTACTION_H
#define ELD_INPUT_INPUTACTION_H

#include "eld/Input/Input.h"
#include "eld/Support/Path.h"
#include <string>
#include <vector>

namespace eld {

class InputBuilder;
class LinkerConfig;
class Input;

//===----------------------------------------------------------------------===//
// Base InputAction
//===----------------------------------------------------------------------===//
/** \class InputAction
 *  \brief InputAction is a command object to construct eld::InputTree.
 */
class InputAction {
public:
  enum InputActionKind {
    AddNeeded,
    AsNeeded,
    PushState,
    PopState,
    BDynamic,
    BStatic,
    DefSym,
    EndGroup,
    EndLib,
    InputFormat,
    InputFile,
    Namespec,
    NoAddNeeded,
    NoAsNeeded,
    NoWholeArchive,
    Script,
    StartGroup,
    StartLib,
    WholeArchive,
    JustSymbols,
    Version,
  };

protected:
  explicit InputAction(InputActionKind Kind, DiagnosticPrinter *Printer);

public:
  virtual ~InputAction();

  virtual bool activate(InputBuilder &, const LinkerConfig &Config) = 0;

  InputActionKind getInputActionKind() const { return Kind; }

  // Helper functions.
  virtual bool isScript() const { return getInputActionKind() == Script; }

  virtual Input *getInput() const { return nullptr; }

private:
  InputAction();                               // DO_NOT_IMPLEMENT
  InputAction(const InputAction &);            // DO_NOT_IMPLEMENT
  InputAction &operator=(const InputAction &); // DO_NOT_IMPLEMENT

private:
  InputActionKind Kind;
};

/// InputFileAction
class InputFileAction : public InputAction {
public:
  explicit InputFileAction(std::string Name, DiagnosticPrinter *Printer);

  explicit InputFileAction(std::string Name, InputAction::InputActionKind Kind,
                           DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  Input *getInput() const override { return InputNode; }

  ~InputFileAction() override = default;

  // Matches actions that are represented by InputFileAction
  // (plain file, script file, or just-symbols file).
  static bool classof(const InputAction *Action) {
    auto Kind = Action->getInputActionKind();
    return Kind == InputAction::InputActionKind::InputFile ||
           Kind == InputAction::InputActionKind::Script ||
           Kind == InputAction::InputActionKind::JustSymbols;
  }

  const std::string &getFileName() const { return Name; }

  void setFileName(std::string FileName) { Name = FileName; }

protected:
  void setInput(Input *NewInput) { InputNode = NewInput; }

private:
  std::string Name;
  Input *InputNode = nullptr;
};

/// ReplayInputFileAction
class ReplayInputFileAction : public InputFileAction {
public:
  explicit ReplayInputFileAction(std::string Name, DiagnosticPrinter *Printer)
      : InputFileAction(std::move(Name), Printer) {}

  bool activate(InputBuilder &, const LinkerConfig &Config) override;
};

/// NamespecAction
class NamespecAction : public InputAction {
public:
  NamespecAction(const std::string &LibraryNamespec,
                 DiagnosticPrinter *Printer);

  const std::string &getNamespec() const { return NamespecValue; }

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~NamespecAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::Namespec;
  }

  Input *getInput() const override { return InputNode; }

private:
  std::string NamespecValue;
  Input *InputNode = nullptr;
};

/// StartGroupAction
class StartGroupAction : public InputAction {
public:
  explicit StartGroupAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~StartGroupAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::StartGroup;
  }
};

/// StartLibAction
class StartLibAction : public InputAction {
public:
  explicit StartLibAction(DiagnosticPrinter *Printer, bool IsThin = false);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~StartLibAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::StartLib;
  }

  bool isThin() const { return IsThin; }

private:
  bool IsThin = false;
};

/// EndGroupAction
class EndGroupAction : public InputAction {
public:
  explicit EndGroupAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~EndGroupAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::EndGroup;
  }
};

/// EndLibAction
class EndLibAction : public InputAction {
public:
  explicit EndLibAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~EndLibAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() == InputAction::InputActionKind::EndLib;
  }
};

/// WholeArchiveAction
class WholeArchiveAction : public InputAction {
public:
  explicit WholeArchiveAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~WholeArchiveAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::WholeArchive;
  }
};

/// NoWholeArchiveAction
class NoWholeArchiveAction : public InputAction {
public:
  explicit NoWholeArchiveAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~NoWholeArchiveAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::NoWholeArchive;
  }
};

/// AsNeededAction
class AsNeededAction : public InputAction {
public:
  explicit AsNeededAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~AsNeededAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::AsNeeded;
  }
};

/// PushStateAction
class PushStateAction : public InputAction {
public:
  explicit PushStateAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~PushStateAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::PushState;
  }
};

/// PopStateAction
class PopStateAction : public InputAction {
public:
  explicit PopStateAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~PopStateAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::PopState;
  }
};

/// NoAsNeededAction
class NoAsNeededAction : public InputAction {
public:
  explicit NoAsNeededAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~NoAsNeededAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::NoAsNeeded;
  }
};

/// AddNeededAction
class AddNeededAction : public InputAction {
public:
  explicit AddNeededAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~AddNeededAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::AddNeeded;
  }
};

/// NoAddNeededAction
class NoAddNeededAction : public InputAction {
public:
  explicit NoAddNeededAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~NoAddNeededAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::NoAddNeeded;
  }
};

/// BDynamicAction
class BDynamicAction : public InputAction {
public:
  explicit BDynamicAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~BDynamicAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::BDynamic;
  }
};

/// BStaticAction
class BStaticAction : public InputAction {
public:
  explicit BStaticAction(DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  ~BStaticAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() ==
           InputAction::InputActionKind::BStatic;
  }
};

/// DefSymAction
class DefSymAction : public InputAction {
public:
  explicit DefSymAction(std::string AssignmentText, DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  const std::string &getAssignment() const { return Assignment; }

  ~DefSymAction() override = default;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() == InputAction::InputActionKind::DefSym;
  }

private:
  std::string Assignment;
};

/// InputFormatAction handles the processing of '--format|-b <input_format>'
/// command-line options.
class InputFormatAction : public InputAction {
public:
  explicit InputFormatAction(const std::string &InputFormat,
                             DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() == InputActionKind::InputFormat;
  }

private:
  const std::string InputFormat;
};

/// VersionAction handles '-v', which prints the version banner and lets
/// linking continue (unlike '--version', which always short-circuits and
/// is handled directly in parseOptions, not as an InputAction).
class VersionAction : public InputAction {
public:
  explicit VersionAction(const std::vector<std::string> &SupportedTargets,
                         DiagnosticPrinter *Printer);

  bool activate(InputBuilder &, const LinkerConfig &Config) override;

  static bool classof(const InputAction *Action) {
    return Action->getInputActionKind() == InputActionKind::Version;
  }

private:
  std::vector<std::string> SupportedTargets;
};

} // namespace eld

#endif
