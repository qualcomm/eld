//===- FragmentRef.cpp-----------------------------------------------------===//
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
#include "eld/Fragment/FragmentRef.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Fragment/GOT.h"
#include "eld/Fragment/MergeDataFragment.h"
#include "eld/Fragment/OutputSectDataFragment.h"
#include "eld/Fragment/PLT.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/RegionFragmentEx.h"
#include "eld/Fragment/StringFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/EhFrameSection.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ManagedStatic.h"

using namespace eld;

FragmentRef FragmentRef::NullFragmentRef;
FragmentRef FragmentRef::DiscardFragmentRef;

//===----------------------------------------------------------------------===//
// FragmentRef
//===----------------------------------------------------------------------===//
FragmentRef::FragmentRef(Fragment &ReferencedFragment,
                         FragmentRef::Offset OffsetInFragment)
    : ReferencedFragment(&ReferencedFragment),
      FragmentOffset(OffsetInFragment) {}

FragmentRef *FragmentRef::null() { return &NullFragmentRef; }

FragmentRef *FragmentRef::discard() { return &DiscardFragmentRef; }

void FragmentRef::memcpy(void *Dest, size_t NumBytes,
                         Offset ExtraOffset) const {
  // check if the offset is still in a legal range.
  if (nullptr == getFragment())
    return;
  unsigned int TotalOffset = getOffset() + ExtraOffset;
  switch (getFragment()->getKind()) {
  /// FIXME: there is lots of unecessary code duplication here
  case Fragment::MergeString: {
    auto *Strings = static_cast<MergeStringFragment *>(getFragment());
    unsigned int TotalLength = Strings->getSize();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;
    Strings->copyData(Dest, NumBytes, TotalOffset);
    return;
  }
  case Fragment::MergeData: {
    auto *Constants = llvm::cast<MergeDataFragment>(getFragment());
    unsigned int TotalLength = Constants->getSize();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;
    Constants->copyData(Dest, NumBytes, TotalOffset);
    return;
  }
  case Fragment::Region: {
    RegionFragment *RegionFrag = static_cast<RegionFragment *>(getFragment());
    unsigned int TotalLength = RegionFrag->getRegion().size();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;

    RegionFrag->copyData(Dest, NumBytes, TotalOffset);
    return;
  }
  case Fragment::RegionFragmentEx: {
    RegionFragmentEx *RegionFrag =
        static_cast<RegionFragmentEx *>(getFragment());
    unsigned int TotalLength = RegionFrag->getRegion().size();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;

    RegionFrag->copyData(Dest, NumBytes, TotalOffset);
    return;
  }
  case Fragment::String: {
    StringFragment *StringFrag = static_cast<StringFragment *>(getFragment());
    unsigned int TotalLength = StringFrag->getString().size();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;

    std::memcpy(Dest, StringFrag->getString().c_str() + TotalOffset, NumBytes);
    return;
  }
  case Fragment::Stub: {
    Stub *StubFrag = static_cast<Stub *>(getFragment());
    unsigned int TotalLength = StubFrag->getSize();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;
    std::memcpy(Dest, StubFrag->getContent() + TotalOffset, NumBytes);
    return;
  }
  case Fragment::Plt: {
    PLT *P = static_cast<PLT *>(getFragment());
    unsigned int TotalLength = P->getSize();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;
    std::memcpy(Dest, P->getContent().data() + TotalOffset, NumBytes);
    return;
  }
  case Fragment::Got: {
    // The existing GOT bytes are the implicit addend of a relocation
    // targeting this slot (e.g. one created by a plugin through
    // LinkerWrapper::createAndAddUse), so copy the real content.
    // Backend is not accessible here but that is fine as only
    // the TLS IE thread-pointer offset depends on it, and that
    // offset is anyways computed later in ObjectLinker::relocation().
    GOT *G = static_cast<GOT *>(getFragment());
    unsigned int TotalLength = G->getSize();
    if (TotalLength < (TotalOffset + NumBytes))
      NumBytes = TotalLength - TotalOffset;
    std::memcpy(Dest, G->getContent(nullptr).data() + TotalOffset, NumBytes);
    return;
  }
  case Fragment::OutputSectDataFragType:
    llvm_unreachable("OutputSectDataFragment cannot be copied!");
  case Fragment::Fillment:
  default:
    return;
  }
}

FragmentRef::Offset
FragmentRef::getOutputOffset(Module &LinkModule,
                             const LinkerConfig &Config) const {
  if (getFragment()->getOwningSection()->getKind() ==
      LinkerSectionKind::EhFrame) {
    // Find the proper piece
    EhFrameSection *S =
        llvm::dyn_cast<eld::EhFrameSection>(getFragment()->getOwningSection());
    std::vector<EhFramePiece> &Pieces = S->getEhFrameFragment()->getPieces();
    auto Piece = llvm::partition_point(Pieces, [this](const EhFramePiece &P) {
      return P.getOffset() + P.getSize() <= getOffset();
    });
    if (Piece == Pieces.end())
      return getOffset() + Pieces.back().getOutputOffset() -
             Pieces.back().getOffset();

    if (!Piece->hasOutputOffset())
      return -1;
    return getOffset() + Piece->getOutputOffset() - Piece->getOffset();
  }
  /// Correct the output offset for merged strings
  if (getFragment()->isMergeStr()) {
    auto *MSF = llvm::cast<MergeStringFragment>(getFragment());
    OutputSectionEntry *O = getOutputSection();
    /// A symbol defined in a merge string section may have a value at or beyond
    /// the end of the section (e.g. an end-of-section marker). Match GNU ld:
    /// clamp the offset to the end of the output section and warn if it points
    /// to more than 1-byte past the input merge section.
    uint64_t SectionSize = MSF->getOwningSection()->getSize();
    if (getOffset() >= SectionSize) {
      if (getOffset() > SectionSize)
        Config.raise(Diag::warn_merge_string_offset_beyond_end)
            << getOffset()
            << MSF->getOwningSection()->getLocation(0, Config.getOptions())
            << SectionSize << O->getSection()->getName();
      return O->getSection()->getSize();
    }
    const MergeableString *S = MSF->findString(getOffset());
    assert(S);
    /// The target string could be a suffix
    uint32_t OffsetInString = getOffset() - S->InputOffset;
    bool GlobalMerge = Config.getOptions().shouldGlobalStringMerge();
    if (const MergeableString *Merged =
            (!S->isAlloc() && GlobalMerge)
                ? LinkModule.getMergedNonAllocString(S)
                : O->getMergedString(S)) {
      assert(S->Exclude);
      assert(!Merged->Exclude);
      assert(Merged->hasOutputOffset());
      return Merged->OutputOffset + OffsetInString;
    }
    assert(!S->Exclude);
    assert(S->hasOutputOffset());
    return S->OutputOffset + OffsetInString;
  }
  if (getFragment()->isMergeData()) {
    auto *MDF = llvm::cast<MergeDataFragment>(getFragment());
    OutputSectionEntry *O = getOutputSection();
    /// Match merge strings for symbols at or beyond the end of a mergeable
    /// constant section: clamp the offset to the end of the output section and
    /// warn if it points to more than 1-byte past the input section.
    uint64_t SectionSize = MDF->getOwningSection()->getSize();
    if (getOffset() >= SectionSize) {
      if (getOffset() > SectionSize)
        Config.raise(Diag::warn_merge_string_offset_beyond_end)
            << getOffset()
            << MDF->getOwningSection()->getLocation(0, Config.getOptions())
            << SectionSize << O->getSection()->getName();
      return O->getSection()->getSize();
    }
    const MergeableConstant *C = MDF->getConstantAtOffset(getOffset());
    assert(C);
    uint32_t OffsetInConstant = getOffset() - C->InputOffset;
    if (const MergeableConstant *Merged = O->getMergedConstant(C)) {
      assert(C->Exclude);
      assert(!Merged->Exclude);
      assert(Merged->hasOutputOffset());
      return Merged->OutputOffset + OffsetInConstant;
    }
    assert(!C->Exclude);
    assert(C->hasOutputOffset());
    return C->OutputOffset + OffsetInConstant;
  }
  /// Correct the output offset for pending RISC-V relaxation deletions that
  /// haven't been physically applied to the fragment yet.
  if (auto *RFE = llvm::dyn_cast<RegionFragmentEx>(getFragment()))
    return RFE->getOffset(Config.getDiagEngine()) + RFE->mapOffset(getOffset());

  Offset Result = 0;
  if (nullptr != getFragment())
    Result = getFragment()->getOffset(Config.getDiagEngine());
  return (Result + getOffset());
}

ELFSection *FragmentRef::getOutputELFSection() const {
  if (isNull() || isDiscard())
    return nullptr;
  return getFragment()->getOutputELFSection();
}

OutputSectionEntry *FragmentRef::getOutputSection() const {
  ELFSection *ES = getOutputELFSection();
  if (!ES)
    return nullptr;
  return ES->getOutputSection();
}
