//===- DiagAttribute.inc---------------------------------------------------===//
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

// General

// ARM attributes
DIAG(warn_mismatch_enum_size, DiagnosticEngine::Warning,
     "the size of enumerated data item in input %0 (value=%1) is not "
     "compatible with the output (value=%2).")
DIAG(err_mismatch_r9_use, DiagnosticEngine::Error,
     "conflicting way to use R9. %2: `%1', previously seen: `%0'")
DIAG(err_mismatch_attr, DiagnosticEngine::Error,
     "%0 in input %1 (value=%2) is not "
     "compatible with the output (value=%3).")
