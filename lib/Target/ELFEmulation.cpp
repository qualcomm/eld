//===- ELFEmulation.cpp----------------------------------------------------===//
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
#include "eld/Target/ELFEmulation.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Input/ELDDirectory.h"
#include "llvm/Support/FileSystem.h"

using namespace eld;

bool eld::ELDEmulateELF(LinkerScript &pScript, LinkerConfig &pConfig) {
  if (pConfig.getOptions().nostdlib())
    return true;
  auto Sysroot = pConfig.getSearchDirs().hasSysRoot()
                     ? pConfig.getSearchDirs().getSysRoot().native()
                     : "";
  auto LibPath = ELDDirectory("=/lib", Sysroot);
  auto UsrLibPath = ELDDirectory("=/usr/lib", Sysroot);
  if (llvm::sys::fs::is_directory(LibPath.getName()))
    pConfig.getSearchDirs().insert("=/lib");
  if (llvm::sys::fs::is_directory(UsrLibPath.getName()))
    pConfig.getSearchDirs().insert("=/usr/lib");
  return true;
}
