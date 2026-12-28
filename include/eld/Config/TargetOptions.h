//===- TargetOptions.h-----------------------------------------------------===//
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
#ifndef ELD_CONFIG_TARGETOPTIONS_H
#define ELD_CONFIG_TARGETOPTIONS_H

#include "eld/Script/WildcardPattern.h"
#include "llvm/TargetParser/Triple.h"
#include <string>

namespace eld {

class LinkerScript;

/** \class TargetOptions
 *  \brief TargetOptions collects the options that dependent on a target
 *  backend.
 */
class TargetOptions {
public:
  enum Endian { Little, Big, Unknown };

public:
  typedef std::vector<WildcardPattern *> WildCardVecTy;
  TargetOptions() = default;

  TargetOptions(const std::string &TripleName);

  ~TargetOptions();

  const llvm::Triple &getTriple() const { return *Triple; }

  void setTriple(const std::string &TripleName);

  void setTriple(const llvm::Triple &TargetTriple);

  const std::string &getArch() const { return ArchName; }

  void setArch(const std::string Architecture);

  bool hasArch() const { return !ArchName.empty(); }

  const std::string &getTargetCPU() const { return TargetCPU; }

  void setTargetCPU(const std::string &CPU);

  Endian getEndian() const { return TargetEndianness; }

  void setEndian(Endian ByteOrder) { TargetEndianness = ByteOrder; }

  bool isLittleEndian() const { return (Little == TargetEndianness); }
  bool isBigEndian() const { return (Big == TargetEndianness); }

  unsigned int getBitClass() const { return BitClass; }

  void setBitClass(unsigned int Bits) { BitClass = Bits; }

  bool is32Bits() const { return (32 == BitClass); }
  bool is64Bits() const { return (64 == BitClass); }

  bool hasTriple() const { return !!Triple; }

  void addEntrySection(LinkerScript &Script, llvm::StringRef Pattern);

  WildCardVecTy &getEntrySections();

private:
  std::optional<llvm::Triple> Triple;
  std::string ArchName;
  std::string TargetCPU;
  std::string TargetFS;
  Endian TargetEndianness = Unknown;
  unsigned int BitClass = 0;
  std::vector<WildcardPattern *> EntrySections;
};

} // namespace eld

#endif
