//===- Path.inc------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include <stdlib.h>

std::string Path::getFullPath(const std::string &Path) {
  char *Result = ::realpath(Path.c_str(), nullptr);
  if (!Result)
    return Path;
  std::string FullPath(Result);
  ::free(Result);
  return FullPath;
}
