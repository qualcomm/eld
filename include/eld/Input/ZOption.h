//===- ZOption.h-----------------------------------------------------------===//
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

#ifndef ELD_INPUT_ZOPTION_H
#define ELD_INPUT_ZOPTION_H

#include "llvm/Support/DataTypes.h"

namespace eld {

/** \class ZOption
 *  \brief The -z options for GNU ld compatibility.
 */
class ZOption {
public:
  enum ZOptionKind {
    CombReloc,
    CommPageSize,
    DeadRelocInNonAlloc,
    Defs,
    ExecStack,
    Global,
    InitFirst,
    InterPose,
    Lazy,
    LoadFltr,
    MaxPageSize,
    MulDefs,
    NoCombReloc,
    NoCopyReloc,
    NoDefaultLib,
    NoDelete,
    NoExecStack,
    NoGnuStack,
    SeparateCode,
    SeparateLoadableSegments,
    NoSeparateCode,
    NoRelro,
    Now,
    Origin,
    Relro,
    Text,
    NoText,
    ForceBTI,
    ForcePACPLT,
    Unknown
  };

public:
  ZOption(ZOptionKind Kind, uint64_t PageSize)
      : Kind(Kind), PageSize(PageSize) {}

  ZOption(ZOptionKind Kind, std::string File) : Kind(Kind), File(File) {}

  ZOptionKind getKind() const { return Kind; }

  void setKind(ZOptionKind NewKind) { Kind = NewKind; }

  uint64_t getPageSize() const { return PageSize; }

  void setPageSize(uint64_t NewPageSize) { PageSize = NewPageSize; }

  void setFile(std::string NewFile) { File = NewFile; }

  std::string getFile() const { return File; }

private:
  ZOptionKind Kind;
  uint64_t PageSize = 0;
  std::string File;
};

} // namespace eld

#endif
