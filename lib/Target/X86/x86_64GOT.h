//===- x86_64GOT.h---------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
#ifndef ELD_TARGET_x86_64_GOT_H
#define ELD_TARGET_x86_64_GOT_H

#include "eld/Core/Module.h"
#include "eld/Fragment/GOT.h"
#include "eld/Support/Memory.h"
#include "eld/Target/GNULDBackend.h"

namespace eld {

/** \class x86_64GOT
 *  \brief x86_64 Global Offset Table.
 */

class x86_64GOT : public GOT {
public:
  // Going to be used by GOTPLT0
  x86_64GOT(GOTType T, ELFSection *O, ResolveInfo *R, uint32_t Align,
            uint32_t Size)
      : GOT(T, O, R, Align, Size) {
    if (O)
      O->addFragmentAndUpdateSize(this);
  }

  // Helper constructor for GOT.
  x86_64GOT(GOTType T, ELFSection *O, ResolveInfo *R)
      : GOT(T, O, R, /*Align=*/8, /*Size=*/8) {
    if (O)
      O->addFragmentAndUpdateSize(this);
  }

  ~x86_64GOT() override = default;

  virtual x86_64GOT *getFirst() { return this; }

  virtual x86_64GOT *getNext() { return nullptr; }

  virtual llvm::ArrayRef<uint8_t>
  getContent(const GNULDBackend *) const override {
    Value = 0;

    if (getValueType() == GOT::SymbolValue) {
      Value = getSymInfo()->getOutputSymbol()->getValue();
    } else if (getValueType() == GOT::TLSStaticSymbolValue) {
      if (GotType == GOT::TLS_IE) {
        // IE model: TP offset
        Value = getSymInfo()->getOutputSymbol()->getValue() -
                GNULDBackend::getTLSTemplateSize();
      } else if (GotType == GOT::TLS_GD) {
        // GD model, non-preemptible: DTV offset (second entry of pair)
        // First entry gets DTPMOD64 relocation, second entry filled here
        Value = getSymInfo()->getOutputSymbol()->getValue();
      }
    }

    return llvm::ArrayRef(reinterpret_cast<uint8_t *>(&Value), sizeof(Value));
  }

  static x86_64GOT *Create(ELFSection *O, ResolveInfo *R) {
    return make<x86_64GOT>(GOT::Regular, O, R);
  }

private:
  mutable uint64_t Value = 0;
};

/** \class x86_64GOTPLT0
 *  \brief First 24 bytes of .got.plt section.
 *
 *  Layout (3 x 8-byte entries):
 *  - [0-7]:   .dynamic section address (set at link time)
 *  - [8-15]:  Reserved for link_map (set by dynamic linker)
 *  - [16-23]: Reserved for _dl_runtime_resolve (set by dynamic linker)
 */
class x86_64GOTPLT0 : public x86_64GOT {
public:
  x86_64GOTPLT0(ELFSection *O, Module *M)
      : x86_64GOT(GOT::GOTPLT0, O, nullptr, /*Align=*/8, /*Size=*/24), M(M) {}

  x86_64GOT *getFirst() override { return this; }

  x86_64GOT *getNext() override { return nullptr; }

  virtual llvm::ArrayRef<uint8_t>
  getContent(const GNULDBackend *) const override {
    // Fill first qword with .dynamic address for resolver protocol.
    memset(Value, 0, sizeof(Value));
    if (M) {
      if (ELFSection *Dyn = M->getSection(".dynamic")) {
        uint64_t DynAddr = Dyn->getAddr();
        memcpy(Value, &DynAddr, sizeof(uint64_t));
      }
    }
    return llvm::ArrayRef(Value, sizeof(Value));
  }

  static x86_64GOTPLT0 *Create(ELFSection *O, Module *M);

private:
  Module *M;
  mutable uint8_t Value[24];
};

/** \class x86_64GOTPLTN
 *  \brief GOT entry for PLT function.
 *
 *  Each function with a PLT entry has a corresponding GOTPLTN entry.
 *  Initially points to PLT entry + 6 (the pushq instruction).
 *  Updated by dynamic linker on first call to point to actual function for the
 * case of lazy binding.
 */

class x86_64GOTPLTN : public x86_64GOT {
public:
  x86_64GOTPLTN(ELFSection *O, ResolveInfo *R)
      : x86_64GOT(GOT::GOTPLTN, O, R, /*Align=*/8, /*Size=*/8) {}

  x86_64GOT *getFirst() override { return this; }

  x86_64GOT *getNext() override { return nullptr; }

  // Link to corresponding PLT entry for address calculation
  void setPLTEntry(Fragment *Entry) { PLTEntry = Entry; }

  // For IFUNC/IRELATIVE, do not pre-fill the GOTPLT entry; startup will set it.
  void setNoInit(bool SkipInit) { NoInit = SkipInit; }

  virtual llvm::ArrayRef<uint8_t>
  getContent(const GNULDBackend *) const override {
    Value = 0;
    if (shouldSkipInit())
      return llvm::ArrayRef(reinterpret_cast<uint8_t *>(&Value), sizeof(Value));
    Fragment *Entry = getPLTEntry();
    ELFSection *PltSection = Entry->getOwningSection()->getOutputELFSection();

    // Point to PLT entry + 6 (pushq instruction)

    Value = PltSection->getAddr() + Entry->getOffset() + 6;

    return llvm::ArrayRef(reinterpret_cast<uint8_t *>(&Value), sizeof(Value));
  }

  static x86_64GOTPLTN *Create(ELFSection *O, ResolveInfo *R);

private:
  Fragment *getPLTEntry() const { return PLTEntry; }
  bool shouldSkipInit() const { return NoInit; }

  Fragment *PLTEntry = nullptr;
  mutable uint64_t Value;
  bool NoInit = false;
};

class x86_64GDGOT : public x86_64GOT {
public:
  x86_64GDGOT(ELFSection *O, ResolveInfo *R)
      : x86_64GOT(GOT::TLS_GD, O, R),
        Other(make<x86_64GOT>(GOT::TLS_GD, O, R)) {}

  x86_64GOT *getFirst() override { return this; }

  x86_64GOT *getNext() override { return Other; }

  static x86_64GOT *Create(ELFSection *O, ResolveInfo *R) {
    return make<x86_64GDGOT>(O, R);
  }

private:
  x86_64GOT *Other;
};

class x86_64LDGOT : public x86_64GOT {
public:
  x86_64LDGOT(ELFSection *O, ResolveInfo *R)
      : x86_64GOT(GOT::TLS_LD, O, R),
        Other(make<x86_64GOT>(GOT::TLS_LD, O, R)) {}

  x86_64GOT *getFirst() override { return this; }

  x86_64GOT *getNext() override { return Other; }

  static x86_64GOT *Create(ELFSection *O, ResolveInfo *R) {
    return make<x86_64LDGOT>(O, R);
  }

private:
  x86_64GOT *Other;
};

class x86_64IEGOT : public x86_64GOT {
public:
  x86_64IEGOT(ELFSection *O, ResolveInfo *R) : x86_64GOT(GOT::TLS_IE, O, R) {}

  x86_64GOT *getFirst() override { return this; }

  x86_64GOT *getNext() override { return nullptr; }

  static x86_64GOT *Create(ELFSection *O, ResolveInfo *R) {
    return make<x86_64IEGOT>(O, R);
  }
};
} // namespace eld

#endif
