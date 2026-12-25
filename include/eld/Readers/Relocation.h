//===- Relocation.h--------------------------------------------------------===//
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
#ifndef ELD_READERS_RELOCATION_H
#define ELD_READERS_RELOCATION_H

#include "eld/Config/Config.h"
#include "eld/Fragment/FragmentRef.h"
#include <string>
#include <unordered_map>

namespace eld {

class GeneralOptions;
class Module;
class ResolveInfo;
class Relocator;
class LinkerConfig;
class ELFSection;
class ELFSegment;

class Relocation {

public:
  typedef uint64_t Address; // FIXME: use SizeTrait<T>::Address instead
  typedef uint64_t DWord;   // FIXME: use SizeTrait<T>::Word instead
  typedef int64_t SWord;    // FIXME: use SizeTrait<T>::SWord instead
  typedef uint32_t Size;
  typedef uint32_t Type;

  Relocation() = default;

  Relocation(Type Kind, FragmentRef *Location, Address Value, DWord Data);

  Relocation(const Relocator *TargetRelocator, Type Kind, FragmentRef *Location,
             Address Value);

  ~Relocation();

public:
  /// Create - produce an empty relocation entry
  static Relocation *Create();

  static Relocation *Create(Type Kind, Size SizeInBits, FragmentRef *Location,
                            Address Value = 0);

  /// type - relocation type
  Type getType() const { return RelocType; }

  /// symValue - S value - the symbol address
  Address symValue(Module &M, const LinkerConfig &Config) const;

  /// symOffset - Offset of the symbol
  Address symOffset(Module &M, const LinkerConfig &Config) const;

  // Return the relocation target section.
  ELFSection *targetSection() const;

  // Return the relocation output section.
  ELFSection *outputSection() const;

  /// addend - A value
  Address getAddend() const { return Addend; }

  /// place - P value - address of the place being relocated
  Address place(Module &M, const LinkerConfig &Config) const;

  /// size - the size of the relocation in bit
  Size size(Relocator &TargetRelocator) const;

  /// symbol info - binding, type
  ResolveInfo *getSymInfo() const { return SymbolInfo; }

  /// target - the target data to relocate
  const DWord &getTarget() const { return TargetData; }

  DWord &getTarget() { return TargetData; }

  /// targetRef - the reference of the target data
  FragmentRef *getTargetRef() const { return TargetRef; }

  void setTargetRef(FragmentRef *Location) { TargetRef = Location; }

  size_t getOffset() const;

  /// Returns true if the relocation is successfully applied; Otherwise returns
  /// false.
  bool apply(Relocator &TargetRelocator, const LinkerConfig &Config);

  std::string getSourcePath(const GeneralOptions &options) const;

  std::string getTargetPath(const GeneralOptions &options) const;

  /// updateAddend - A relocation with a section symbol must update addend
  /// before reading its value.
  void updateAddend(Module &M, const LinkerConfig &Config);

  /// ----- modifiers ----- ///
  void setType(Type Kind);

  void setAddend(Address Value);

  void setSymInfo(ResolveInfo *Info);

  void setTargetData(DWord Data);

  void modifyRelocationFragmentRef(FragmentRef *fragRef);

  FragmentRef *targetFragRef() const;

  static std::string getFragmentPath(ResolveInfo *symInfo, Fragment *frag,
                                     const GeneralOptions &options);

  static std::string getSymbolName(const ResolveInfo *R, bool shouldDemangle);

  static std::string getSectionName(const ELFSection *S,
                                    const GeneralOptions &options);

  ELFSegment *getTargetSegment() const;

  bool shouldUsePLTAddr() const;

  bool isMergeKind() const;

  void issueSignedOverflow(Relocator &R, const LinkerConfig &Config,
                           int64_t Value, int64_t Min, int64_t Max) const;

  void issueUnsignedOverflow(Relocator &R, const LinkerConfig &Config,
                             uint64_t Value, uint64_t Min, uint64_t Max) const;

  bool issueUnencodableImmediate(Relocator &R, const LinkerConfig &Config,
                                 int64_t Imm) const;

private:
  /// SymbolInfo - resolved symbol info of relocation target symbol
  ResolveInfo *SymbolInfo = nullptr;

  /// TargetRef - FragmentRef of the place being relocated
  FragmentRef *TargetRef = nullptr;

  /// Addend - the addend
  Address Addend = 0;

  /// TargetData - target data of the place being relocated
  DWord TargetData = 0;

  /// RelocType - the type of the relocation entries
  Type RelocType = 0;
};

} // namespace eld

#endif
