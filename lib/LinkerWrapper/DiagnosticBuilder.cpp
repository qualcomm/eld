//===- DiagnosticBuilder.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/PluginAPI/DiagnosticBuilder.h"
#include "eld/Diagnostics/MsgHandler.h"
using namespace eld::plugin;

DiagnosticBuilder::DiagnosticBuilder(eld::MsgHandler *MsgHandler)
    : m_MsgHandler(MsgHandler) {}

DiagnosticBuilder::~DiagnosticBuilder() { delete m_MsgHandler; }

const DiagnosticBuilder &
DiagnosticBuilder::operator<<(const std::string &Text) const {
  *m_MsgHandler << Text;
  return *this;
}
const DiagnosticBuilder &DiagnosticBuilder::operator<<(const char *Text) const {
  *m_MsgHandler << Text;
  return *this;
}
const DiagnosticBuilder &DiagnosticBuilder::operator<<(int Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &
DiagnosticBuilder::operator<<(unsigned int Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &DiagnosticBuilder::operator<<(long Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &DiagnosticBuilder::operator<<(long long Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &
DiagnosticBuilder::operator<<(unsigned long Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &
DiagnosticBuilder::operator<<(unsigned long long Value) const {
  *m_MsgHandler << Value;
  return *this;
}
const DiagnosticBuilder &DiagnosticBuilder::operator<<(bool Value) const {
  *m_MsgHandler << Value;
  return *this;
}
