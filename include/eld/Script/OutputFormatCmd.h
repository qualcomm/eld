//===- OutputFormatCmd.h---------------------------------------------------===//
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
#ifndef ELD_SCRIPT_OUTPUTFORMATCMD_H
#define ELD_SCRIPT_OUTPUTFORMATCMD_H

#include "eld/Script/ScriptCommand.h"
#include <string>
#include <vector>

namespace eld {

class Module;

/** \class OutputFormatCmd
 *  \brief This class defines the interfaces to OutputFormat command.
 */

class OutputFormatCmd : public ScriptCommand {
public:
  typedef std::vector<std::string> FormatList;

public:
  OutputFormatCmd(const std::string &Format);
  OutputFormatCmd(const std::string &DefaultFormat,
                  const std::string &BigEndianFormat,
                  const std::string &LittleEndianFormat);

  void dump(llvm::raw_ostream &Outs) const override;

  static bool classof(const ScriptCommand *LinkerScriptCommand) {
    return LinkerScriptCommand->getKind() == ScriptCommand::OUTPUT_FORMAT;
  }

  eld::Expected<void> activate(Module &CurModule,
                               LinkerConfig &Config) override;

private:
  FormatList Formats;
};

} // namespace eld

#endif
