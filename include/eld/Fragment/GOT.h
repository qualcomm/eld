//===- GOT.h---------------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_FRAGMENT_GOT_H
#define ELD_FRAGMENT_GOT_H

#include "eld/Fragment/Fragment.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/DataTypes.h"
#include <string>
#include <vector>

namespace eld {

class GNULDBackend;
class LinkerConfig;
class ResolveInfo;

class GOT : public Fragment {
public:
  // GOT Types.
  enum GOTType {
    Regular,  /* Regular GOT Slots */
    GOTPLT0,  /* GOT slot for PLT0 */
    GOTPLTN,  /* GOT slot for PLTN */
    TLS_DESC, /* TLS DESC */
    TLS_GD,   /* GD GOT Slots */
    TLS_LD,   /* LD GOT Slots */
    TLS_IE,   /* IE GOT Slots */
    TLS_LE    /* LE GOT Slots */
  };

  enum ValueType { Default, SymbolValue, TLSStaticSymbolValue };

public:
  GOT(GOTType EntryType, ELFSection *Section, ResolveInfo *Info, uint32_t Align,
      uint32_t Size);

  virtual ~GOT();

  /// name - name of this stub
  virtual const std::string getName() const;

  /// getContent - content of the stub
  /// Backend may be null when the content is read before layout, for
  /// example by FragmentRef::memcpy while creating a relocation. The
  /// thread-pointer offset used by TLS IE slots is then treated as 0.
  virtual llvm::ArrayRef<uint8_t>
  getContent(const GNULDBackend *Backend) const = 0;

  virtual size_t getSize() const override;

  /// symInfo - ResolveInfo of this GOT.
  ResolveInfo *getSymInfo() const { return EntrySymbol; }

  /// ----- modifiers ----- ///
  void setSymInfo(ResolveInfo *Info);

  // Stub is a kind of Fragment with type of GOT.
  static bool classof(const Fragment *F) {
    return F->getKind() == Fragment::Got;
  }

  static bool classof(const GOT *) { return true; }

  virtual eld::Expected<void> emit(MemoryRegion &Mr, Module &M,
                                   const LinkerConfig &Config) override;

  void setValueType(ValueType Kind) { EntryValueType = Kind; }

  ValueType getValueType() const { return EntryValueType; }

  // -- GOT Type
  GOTType getType() const { return GotType; }

  static llvm::StringRef getGOTTypeAsStr(GOTType EntryType);

protected:
  /// Thread pointer to executable TLS block offset, or 0 if Backend is null
  /// or the offset has not been computed yet.
  static uint64_t getTPOffset(const GNULDBackend *Backend);

  ResolveInfo *EntrySymbol;
  size_t EntrySize;
  ValueType EntryValueType = Default;
  GOTType GotType;
};

} // namespace eld

#endif
