//===- Stub.h--------------------------------------------------------------===//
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

#ifndef ELD_FRAGMENT_STUB_H
#define ELD_FRAGMENT_STUB_H

#include "eld/Fragment/Fragment.h"
#include "eld/Readers/Relocation.h"
#include "llvm/ADT/iterator_range.h"
#include <string>
#include <vector>

namespace eld {

class Module;
class DiagnosticEngine;
class InputFile;
class IRBuilder;
class LinkerConfig;
class Relocation;
class ResolveInfo;

class Stub : public Fragment {
public:
  typedef Relocation::DWord DWord;
  typedef Relocation::SWord SWord;
  typedef Relocation::Type Type;
  class Fixup {
  public:
    Fixup(DWord Offset, SWord Addend, Type RelocType)
        : FixupOffset(Offset), FixupAddend(Addend), FixupType(RelocType) {}

    ~Fixup() = default;

    DWord getOffset() const { return FixupOffset; }

    SWord getAddend() const { return FixupAddend; }

    Type getType() const { return FixupType; }

  private:
    DWord FixupOffset;
    SWord FixupAddend;
    Type FixupType;
  };

public:
  typedef std::vector<Fixup *> FixupListType;
  typedef FixupListType::const_iterator const_fixup_iterator;
  using FixupRange = llvm::iterator_range<FixupListType::iterator>;

public:
  Stub();

  virtual ~Stub();

  /// clone - clone function for stub factory to create the corresponding stub
  virtual Stub *clone(InputFile *, Relocation *R, eld::IRBuilder *,
                      const LinkerConfig &Config) = 0;

  /// clone - clone function for stub factory to create the corresponding stub
  /// from a fragment instead.
  virtual Stub *clone(InputFile *, Relocation *R, Fragment *Frag,
                      eld::IRBuilder *, const LinkerConfig &Config) {
    return nullptr;
  }

  // Check if reloc is in range.
  virtual bool isRelocInRange(const Relocation *Reloc, int64_t TargetAddr,
                              int64_t &Offset, Module &Module,
                              const LinkerConfig &Config) const = 0;

  virtual bool isNeeded(const Relocation *Reloc, int64_t TargetAddr,
                        Module &Module, const LinkerConfig &Config) const {
    return false;
  }

  virtual bool supportsPIC() const { return false; }

  /// Whether to use the PLT entry address when checking if this stub is needed.
  virtual bool shouldUsePLTAddrForRangeCheck() const { return supportsPIC(); }

  /// name - name of this stub
  virtual const std::string &getName() const = 0;

  /// getContent - content of the stub
  virtual const uint8_t *getContent() const = 0;

  /// size - size of the stub + padding
  virtual size_t getSize() const override;

  /// symInfo - ResolveInfo of this Stub
  ResolveInfo *getSymInfo() { return StubSymbol; }

  const ResolveInfo *getSymInfo() const { return StubSymbol; }

  /// symValue - initial value for stub's symbol
  virtual uint64_t initSymValue() const { return 0x0; }

  /// getRealAddend - get the real value of addend
  virtual uint32_t getRealAddend(const Relocation &Reloc,
                                 DiagnosticEngine *DiagEngine) const {
    return Reloc.getAddend();
  }

  ///  -----  Fixup  -----  ///
  FixupRange getFixups() {
    return llvm::make_range(FixupList.begin(), FixupList.end());
  }

  /// ----- modifiers ----- ///
  void setSymInfo(ResolveInfo *Info);

  void setSavedSymInfo(ResolveInfo *Info) { TargetSymbol = Info; }

  ResolveInfo *getSavedSymInfo() const { return TargetSymbol; }

  // Stub is a kind of Fragment with type of Stub
  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Stub;
  }

  static bool classof(const Stub *) { return true; }

  virtual eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                                   const LinkerConfig &Config) override;

  virtual bool isCompatible(Stub *S) const { return true; }

  virtual std::string getStubName(const Relocation &Reloc, bool IsClone,
                                  bool IsSectionRelative,
                                  int64_t NumBranchIsland, int64_t NumClone,
                                  uint32_t RelocAddend,
                                  bool UseOldStyleTrampolineName) const;

  std::string
  getTargetSymbolContextForReloc(const Relocation &Reloc, uint32_t RelocAddend,
                                 bool UseOldStyleTrampolineName) const;

protected:
  /// addFixup - add a fixup for this stub to build a relocation
  void addFixup(DWord Offset, SWord Addend, Type RelocType);

  /// addFixup - add a fixup from a existing fixup of the prototype
  void addFixup(const Fixup &ExistingFixup);

private:
  ResolveInfo *StubSymbol = nullptr;
  ResolveInfo *TargetSymbol = nullptr; // Saves the symbol for which the
                                       // trampoline was created.
  FixupListType FixupList;

protected:
  size_t ThisSize = 0;
};

} // namespace eld

#endif
