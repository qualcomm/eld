//===- StrToken.cpp--------------------------------------------------------===//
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
#include "eld/Script/StrToken.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// StrToken
//===----------------------------------------------------------------------===//
StrToken::StrToken(const std::string &Text, StrToken::Kind TokenType)
    : Name(Text), TokenKind(TokenType) {}

std::string StrToken::getDecoratedName() const {
  std::string DecoratedName;
  if (isQuoted() || isLeftQuoted())
    DecoratedName = "\"";
  DecoratedName += getName();
  if (isQuoted() || isRightQuoted())
    DecoratedName += "\"";
  return DecoratedName;
}
