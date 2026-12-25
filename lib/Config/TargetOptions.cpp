//===- TargetOptions.cpp---------------------------------------------------===//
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
#include "eld/Config/TargetOptions.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Support/Memory.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// TargetOptions
//===----------------------------------------------------------------------===//
TargetOptions::TargetOptions(const std::string &TripleName) {
  setTriple(TripleName);
}

TargetOptions::~TargetOptions() {}

void TargetOptions::setTriple(const llvm::Triple &TargetTriple) {
  Triple = TargetTriple;
}

void TargetOptions::setTriple(const std::string &TripleName) {
  llvm::Triple ParsedTriple(TripleName);
  Triple = ParsedTriple;
}

void TargetOptions::setArch(const std::string Architecture) {
  ArchName = Architecture;
}

void TargetOptions::setTargetCPU(const std::string &CPU) { TargetCPU = CPU; }

void TargetOptions::addEntrySection(LinkerScript &Script,
                                    llvm::StringRef Pattern) {
  WildcardPattern *Pat = make<WildcardPattern>(Pattern);
  EntrySections.emplace_back(Pat);
  Script.registerWildCardPattern(Pat);
}

TargetOptions::WildCardVecTy &TargetOptions::getEntrySections() {
  return EntrySections;
}
