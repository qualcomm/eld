//===- ArchiveFile.h-------------------------------------------------------===//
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
#ifndef ELD_INPUT_ARCHIVEFILE_H
#define ELD_INPUT_ARCHIVEFILE_H

#include "eld/Input/InputFile.h"
#include "eld/Support/MemoryArea.h"
#include "llvm/ADT/DenseMap.h"
#include <cstddef>
#include <optional>
#include <vector>

namespace eld {
struct ArchiveFileInfo;
class DiagnosticPrinter;
class ArchiveFile : public InputFile {
public:
  struct Symbol {
    enum SymbolStatus : uint8_t { Include, Exclude, Unknown };

    enum SymbolType : uint8_t {
      Uninitialized,
      NoType,
      DefineData,
      DefineFunction,
      Common,
      Weak
    };

    uint32_t NameOffset;
    uint32_t NameSize;
    uint32_t FileOffset;
    SymbolStatus Status;
    SymbolType Type;
  };

  typedef std::vector<Symbol> SymTabType;

public:
  ArchiveFile(Input *I, DiagnosticEngine *DiagEngine);

  /// Archive Kind Support.
  enum ArchiveKind { ELF, Bitcode, Mixed, Unknown };

  void setArchiveKind(ArchiveKind K) { AKind = K; }

  ArchiveKind getArchiveKind() const { return AKind; }

  /// Helper functions for figuring out the Kind of Archive.
  bool isBitcodeArchive() const { return AKind == Bitcode; }

  bool isELFArchive() const { return AKind == ELF; }

  bool isMixedArchive() const { return AKind == Mixed; }

  // Returns all members of the archive file.
  std::vector<Input *> const &getAllMembers() const;

  /// numOfSymbols - return the number of symbols in symtab
  size_t numOfSymbols() const;

  // Add a member.
  void addMember(Input *I);

  // Get the Member file, given an offset.
  Input *getLazyLoadMember(off_t FileOffset) const;

  // Add a member that needs to be loaded.
  void addLazyLoadMember(off_t FileOffset, Input *I);

  // Does the archive have Members already parsed ?
  bool hasMembers() const;

  /// Casting support.
  static bool classof(const InputFile *I) {
    return (I->getKind() == InputFile::GNUArchiveFileKind);
  }

  /// getSymbolTable - get the symtab
  SymTabType &getSymbolTable();

  void addSymbol(llvm::StringRef Name, uint32_t FileOffset,
                 uint8_t Type = ArchiveFile::Symbol::NoType,
                 uint8_t Status = ArchiveFile::Symbol::Unknown);

  llvm::StringRef getSymbolName(const Symbol &S) const {
    return llvm::StringRef(getContents().data() + S.NameOffset, S.NameSize);
  }

  /// getObjFileOffset - get the file offset that represent a object file
  uint32_t getObjFileOffset(size_t SymbolIndex) const;

  /// getSymbolStatus - get the status of a symbol
  enum Symbol::SymbolStatus getSymbolStatus(size_t SymbolIndex) const;

  /// setSymbolStatus - set the status of a symbol
  void setSymbolStatus(size_t SymbolIndex, enum Symbol::SymbolStatus Status);

  Input *createMemberInput(llvm::StringRef MemberName, MemoryArea *Data,
                           off_t ChildOffset);

  /// -------------------------Export/NoExport---------------------------
  bool getNoExport() const { return NoExport; }

  void setNoExport(bool ShouldNotExport = true) { NoExport = ShouldNotExport; }

  virtual ~ArchiveFile() = default;

  size_t getLoadedMemberCount() const;

  void incrementLoadedMemberCount();

  size_t getTotalMemberCount() const;

  bool isThin() const { return IsThin; }

  bool isThinArchive() const override { return IsThin; }

  void setThinArchive() { IsThin = true; }

  bool hasVisitedInput() const { return HasVisitedInput; }

  void setVisitedInput(bool Visited = true) { HasVisitedInput = Visited; }

  void initArchiveFileInfo();

  void setArchiveFileInfo(ArchiveFileInfo *PAFI) { AFI = PAFI; }

  ArchiveFileInfo *getArchiveFileInfo() const { return AFI; }

private:
  ArchiveFileInfo *AFI = nullptr;
  size_t ProcessedMemberCount = 0;
  bool NoExport = false;
  ArchiveKind AKind = Unknown;
  bool IsThin = false;
  bool HasVisitedInput = false;
};

} // namespace eld

#endif // ELD_INPUT_ARCHIVEFILE_H
