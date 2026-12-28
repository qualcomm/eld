//===- SectionsCmd.h-------------------------------------------------------===//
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
#ifndef ELD_SCRIPT_SECTIONSCMD_H
#define ELD_SCRIPT_SECTIONSCMD_H

#include "eld/Script/ScriptCommand.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/Support/DataTypes.h"
#include <vector>

namespace eld {

class Module;

/** \class SectionsCmd
 *  \brief This class defines the interfaces to SECTIONS command.
 */

class SectionsCmd : public ScriptCommand {
public:
  typedef std::vector<ScriptCommand *> SectionCommands;
  using SectionCmdRange = llvm::iterator_range<SectionCommands::iterator>;
  using SectionCmdConstRange =
      llvm::iterator_range<SectionCommands::const_iterator>;

public:
  SectionsCmd();

  SectionCmdRange getCommands() {
    return llvm::make_range(Commands.begin(), Commands.end());
  }
  SectionCmdConstRange getCommands() const {
    return llvm::make_range(Commands.begin(), Commands.end());
  }

  const ScriptCommand *front() const { return Commands.front(); }
  ScriptCommand *front() { return Commands.front(); }
  const ScriptCommand *back() const { return Commands.back(); }
  ScriptCommand *back() { return Commands.back(); }

  size_t size() const { return Commands.size(); }

  bool empty() const { return Commands.empty(); }

  void dump(llvm::raw_ostream &Outs) const override;

  void dumpOnlyThis(llvm::raw_ostream &Outs) const override;

  static bool classof(const ScriptCommand *LinkerScriptCommand) {
    return LinkerScriptCommand->getKind() == ScriptCommand::SECTIONS;
  }

  eld::Expected<void> activate(Module &CurModule,
                               LinkerConfig &Config) override;

  void pushBack(ScriptCommand *Command) override;

private:
  SectionCommands Commands;
};

} // namespace eld

#endif
