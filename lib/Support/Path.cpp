//===- Path.cpp------------------------------------------------------------===//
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

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "eld/Support/Path.h"
#include "eld/Config/Config.h"
#include "eld/Support/FileSystem.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Alignment.h"
#include <istream>
#include <locale>
#include <ostream>
#include <string.h>

using namespace eld;
using namespace eld::sys::fs;

//===--------------------------------------------------------------------===//
// Path
//===--------------------------------------------------------------------===//
Path::Path() = default;

Path::Path(const std::string &PathName) : PathName(PathName) {}

Path::Path(const Path &) = default;

Path::~Path() = default;

/// Replace the current path
/// \param PathName the string to replace the current pathname
/// \return a pointer to the current Path
Path &Path::assign(const std::string &PathName) {
  getNativePath().assign(PathName);
  return *this;
}

/// Append A file or directory name to the current Path
/// \param Suffix The file name to append to the current Path
/// \return A pointer to the current Path
Path &Path::append(const Path &Suffix) {
  getNativePath().append(Suffix.getNativePath());
  return *this;
}

/// \return True if this Path is empty, false otherwise
bool Path::empty() const { return getNativePath().empty(); }

/// \return Path including the full file name + extension of the
/// file reffered to by this Path
Path Path::filename() const {
  size_t Pos = getNativePath().find_last_of(separator);
  if (Pos != std::string::npos) {
    ++Pos;
    return Path(getNativePath().substr(Pos));
  }
  return Path(*this);
}

/// \return Path of filename without extention
Path Path::stem() const {
  size_t BeginPos = getNativePath().find_last_of(separator) + 1;
  size_t EndPos = getNativePath().find_last_of(dot);
  return Path(getNativePath().substr(BeginPos, EndPos - BeginPos));
}

/// \return Path containing The file extension of the current file in Path
Path Path::extension() const {
  size_t Pos = getNativePath().find_last_of(dot);
  if (Pos == std::string::npos)
    return Path();
  return Path(getNativePath().substr(Pos));
}

#if defined(ELD_ON_MSVC)
#include "Windows/Path.inc"
#endif
#if defined(ELD_ON_UNIX)
#include "Unix/Path.inc"
#endif
