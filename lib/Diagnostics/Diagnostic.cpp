//===- Diagnostic.cpp------------------------------------------------------===//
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
#include "eld/Diagnostics/Diagnostic.h"
#include "eld/Diagnostics/DiagnosticInfos.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <ctype.h>

using namespace eld;

//===----------------------------------------------------------------------===//
//  Diagnostic
Diagnostic::Diagnostic(DiagnosticEngine &Engine) : DiagEngine(Engine) {}

Diagnostic::~Diagnostic() = default;

// format - format this diagnostic into string, subsituting the formal
// arguments. Append the result to Output.
eld::Expected<void> Diagnostic::format(std::string &Output) const {
  // DWARF LoC diagnostics are not implemented yet.
  eld::Expected<llvm::StringRef> ExpDesc =
      DiagEngine.infoMap().getDescription(getID(), /*UseLoC=*/false);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(ExpDesc);
  llvm::StringRef Desc = ExpDesc.value();
  eld::Expected<void> ExpFormat = format(Desc.begin(), Desc.end(), Output);
  return ExpFormat;
}

const char *Diagnostic::findMatch(char MatchChar, const char *FormatBegin,
                                  const char *FormatEnd) const {
  unsigned int Depth = 0;
  for (; FormatBegin != FormatEnd; ++FormatBegin) {
    if (0 == Depth && *FormatBegin == MatchChar)
      return FormatBegin;
    if (0 != Depth && *FormatBegin == '}')
      --Depth;

    if ('%' == *FormatBegin) {
      ++FormatBegin;
      if (FormatBegin == FormatEnd)
        break;

      if (!isdigit(*FormatBegin) && !ispunct(*FormatBegin)) {
        ++FormatBegin;
        while (FormatBegin != FormatEnd && !isdigit(*FormatBegin) &&
               *FormatBegin != '{')
          ++FormatBegin;

        if (FormatBegin == FormatEnd)
          break;
        if ('{' == *FormatBegin)
          ++Depth;
      }
    }
  } // end of for
  return FormatEnd;
}

// format - format the given formal string, subsituting the formal
// arguments. The result is appended at on the Output.
eld::Expected<void> Diagnostic::format(const char *FormatBegin,
                                       const char *FormatEnd,
                                       std::string &Output) const {
  const char *CurChar = FormatBegin;
  while (CurChar != FormatEnd) {
    if ('%' != *CurChar) {
      const char *NewEnd = std::find(CurChar, FormatEnd, '%');
      Output.append(CurChar, NewEnd);
      CurChar = NewEnd;
      continue;
    }
    if (ispunct(CurChar[1])) {
      Output.push_back(CurChar[1]); // %% -> %.
      CurChar += 2;
      continue;
    }

    // skip the %.
    ++CurChar;

    const char *Modifier = nullptr;
    size_t ModifierLen = 0;

    // we get a modifier
    if (!isdigit(*CurChar)) {
      Modifier = CurChar;
      while (*CurChar == '-' || (*CurChar >= 'a' && *CurChar <= 'z'))
        ++CurChar;
      ModifierLen = CurChar - Modifier;

      // we get an argument
      if ('{' == *CurChar) {
        ++CurChar; // skip '{'
        CurChar = findMatch('}', CurChar, FormatEnd);

        if (CurChar == FormatEnd) {
          // DIAG's format error
          llvm::report_fatal_error(
              llvm::Twine("Mismatched {} in the diagnostic: ") +
              llvm::Twine(getID()));
        }

        ++CurChar; // skip '}'
      }
    }
    if (!isdigit(*CurChar)) {
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::fatal_invalid_diag_format,
          {std::to_string(getID()), std::string(FormatBegin, FormatEnd)}));
    }

    unsigned int ArgNo = *CurChar - '0';
    if (ArgNo >= getNumArgs()) {
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::fatal_missing_diag_args,
          {std::to_string(ArgNo), std::string(FormatBegin, FormatEnd)}));
    }
    ++CurChar; // skip argument number

    DiagnosticEngine::ArgumentKind Kind = getArgKind(ArgNo);
    switch (Kind) {
    case DiagnosticEngine::ak_std_string: {
      if (0 != ModifierLen) {
        llvm::report_fatal_error(
            llvm::Twine("In diagnostic: ") + llvm::Twine(getID()) +
            llvm::Twine(": ") + llvm::Twine(FormatBegin) +
            llvm::Twine("\nNo modifiers for strings yet\n"));
      }
      const std::string &Str = getArgStdStr(ArgNo);
      Output.append(Str.begin(), Str.end());
      break;
    }
    case DiagnosticEngine::ak_c_string: {
      if (0 != ModifierLen) {
        llvm::report_fatal_error(
            llvm::Twine("In diagnostic: ") + llvm::Twine(getID()) +
            llvm::Twine(": ") + llvm::Twine(FormatBegin) +
            llvm::Twine("\nNo modifiers for strings yet\n"));
      }
      const char *Str = getArgCStr(ArgNo);
      if (nullptr == Str)
        Str = "(null)";
      Output.append(Str);
      break;
    }
    case DiagnosticEngine::ak_sint: {
      int Val = getArgSInt(ArgNo);
      llvm::raw_string_ostream(Output) << Val;
      break;
    }
    case DiagnosticEngine::ak_slonglong: {
      long long Val = getArgSLongLong(ArgNo);
      llvm::raw_string_ostream(Output) << Val;
      break;
    }
    case DiagnosticEngine::ak_uint: {
      unsigned int Val = getArgUInt(ArgNo);
      llvm::raw_string_ostream(Output) << Val;
      break;
    }
    case DiagnosticEngine::ak_ulonglong: {
      unsigned long long Val = getArgULongLong(ArgNo);
      llvm::raw_string_ostream(Output) << Val;
      break;
    }
    case DiagnosticEngine::ak_bool: {
      bool Val = getArgBool(ArgNo);
      if (Val)
        Output.append("true");
      else
        Output.append("false");
      break;
    }
    } // end of switch
  } // end of while
  return {};
}
