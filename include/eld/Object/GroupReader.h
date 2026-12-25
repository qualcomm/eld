//===- GroupReader.h-------------------------------------------------------===//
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
#ifndef ELD_OBJECT_GROUPREADER_H
#define ELD_OBJECT_GROUPREADER_H

#include "eld/Core/Module.h"

namespace eld {
class LinkerConfig;
class ObjectLinker;

/** \class GroupReader
 *  \brief GroupReader handles the Group Node in InputTree
 *
 *  A group contains the inputs between --start-group and --end-group.
 */
class GroupReader {
public:
  GroupReader(Module &LinkModule, ObjectLinker *ObjLinker);

  ~GroupReader();

  bool readGroup(InputBuilder::InputIteratorT &CurrentNode,
                 LinkerConfig &Config, bool IsPostLTOPhase = false);

private:
  Module &LinkModule;
  ObjectLinker *ObjLinker;
};

} // namespace eld

#endif
