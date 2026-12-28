//===- ELDDirectory.cpp----------------------------------------------------===//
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

#include "eld/Input/ELDDirectory.h"
#include "eld/Support/FileSystem.h"

using namespace eld;
using namespace eld::sys::fs;

//===----------------------------------------------------------------------===//
// ELDDirectory
//===----------------------------------------------------------------------===//
ELDDirectory::ELDDirectory(llvm::StringRef Path, std::string SysRoot)
    : Name(Path) {
  if (Path.starts_with("=/")) {
    // If a search directory begins with "=", "=" is replaced
    // with the sysroot path.
    Name.assign(SysRoot);
    Name.append(Path.substr(1).str());
    InSysroot = true;
  }
}

ELDDirectory::~ELDDirectory() {}
