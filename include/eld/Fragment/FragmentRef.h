//===- FragmentRef.h-------------------------------------------------------===//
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

#ifndef ELD_FRAGMENT_FRAGMENTREF_H
#define ELD_FRAGMENT_FRAGMENTREF_H

#include "eld/Config/Config.h"
#include "llvm/Support/DataTypes.h"

namespace eld {

class LinkerConfig;
class Module;
class DiagnosticEngine;
class ELFSection;
class Fragment;
class Layout;
class OutputSectionEntry;

/** \class FragmentRef
 *  \brief FragmentRef is a reference to a Fragment's content.
 *
 */
class FragmentRef {
public:
  typedef uint64_t Offset; // FIXME: use SizeTraits<T>::Offset

public:
  static FragmentRef *null();

  static FragmentRef *discard();

  FragmentRef() = default;

  FragmentRef(Fragment &ReferencedFragment, Offset OffsetInFragment = 0);

  /// Copy NumBytes from the fragment at offset() + ExtraOffset to Dest.
  void memcpy(void *Dest, size_t NumBytes, Offset ExtraOffset = 0) const;

  uint32_t getWordAtDest() const {
    uint32_t Dest;
    memcpy(&Dest, sizeof(Dest), 0);
    return Dest;
  }

  // -----  observers  ----- //
  bool isNull() const { return (this == null()); }

  bool isDiscard() const { return this == discard(); }

  Fragment *getFragment() const { return ReferencedFragment; }

  void setFragment(Fragment *NewFragment) { ReferencedFragment = NewFragment; }

  Offset getOffset() const { return FragmentOffset; }

  void setOffset(Offset OffsetInFragment) { FragmentOffset = OffsetInFragment; }

  // Compare two FragmentRefs by underlying (fragment, offset). Each LDSymbol
  // gets its own make<FragmentRef>(...), so pointer-equality is meaningless
  // across symbols of the same definition.
  bool operator==(const FragmentRef &Other) const {
    return getFragment() == Other.getFragment() &&
           getOffset() == Other.getOffset();
  }

  bool operator!=(const FragmentRef &Other) const { return !(*this == Other); }

  Offset getOutputOffset(Module &LinkModule, const LinkerConfig &Config) const;

  ELFSection *getOutputELFSection() const;

  OutputSectionEntry *getOutputSection() const;

private:
  Fragment *ReferencedFragment = nullptr;
  Offset FragmentOffset = 0;

  static FragmentRef NullFragmentRef;
  static FragmentRef DiscardFragmentRef;
};

} // namespace eld

#endif
