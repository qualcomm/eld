//===- GarbageCollection.h-------------------------------------------------===//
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

#ifndef ELD_GARBAGECOLLECTION_GARBAGECOLLECTION_H
#define ELD_GARBAGECOLLECTION_GARBAGECOLLECTION_H

#include "eld/Readers/ELFSection.h"
#include "llvm/ADT/DenseSet.h"
#include <queue>
#include <set>
#include <vector>

namespace eld {

class LDSymbol;
class LinkerConfig;
class Module;
class GNULDBackend;

/** \class GarbageCollection
 *  \brief Implementation of garbage collection for --gc-section.
 *  @ref GNU gold, gc.
 */
class GarbageCollection {
public:
  typedef llvm::DenseSet<Section *> SectionListTy;
  typedef llvm::DenseSet<LDSymbol *> SymbolListTy;
  typedef llvm::DenseSet<Section *> SectionSetTy;

  /** \class SectionReachedListMap
   *  \brief Map the section to the list of sections which it can reach directly
   */
  class SectionReachedListMap {
  public:
    SectionReachedListMap() = default;

    /// Add a reference from one section to another.
    void addReference(Section &Source, Section &Destination);

    /// Get or create the list of sections reachable from Source.
    SectionListTy &getReachedList(Section &Source);

    // Like wise for symbols (commons)
    SymbolListTy &getReachedSymbolList(Section &Source);

    /// Find the list of sections reachable from Source, if present.
    SectionListTy *findReachedList(Section &Source);

    // Like wise for symbols (commons)
    SymbolListTy *findReachedSymbolList(Section &Source);

    // For bit code sections
    void findReachedBitCodeSectionsAndSymbols(Module &LinkModule);

    void enqueueBitcodeSection(Section &InputSection) {
      PendingBitcodeSections.push(&InputSection);
    }

  private:
    typedef llvm::DenseMap<Section *, SectionListTy> ReachedSectionsTy;
    typedef llvm::DenseMap<Section *, SymbolListTy> ReachedSymbolsTy;

  private:
    ReachedSectionsTy ReachedSections;
    // Common symbols dot reside in any sections, hence we need to have
    // a reachibility map for them too
    ReachedSymbolsTy ReachedSymbols;
    // A queue of sections that needs to be postprocessed.
    std::queue<Section *> PendingBitcodeSections;
  };

public:
  GarbageCollection(LinkerConfig &LinkConfig, const GNULDBackend &TargetBackend,
                    Module &LinkModule);
  ~GarbageCollection();

  /// run - do garbage collection
  bool run(const std::string &Phase, bool CommonSectionsOnly = false);

  // is section part of garbage collection ?
  bool mayProcessGC(const ELFSection &Section) const;

private:
  void setUpReachedSectionsAndSymbols();
  void findReferencedSectionsAndSymbols(SectionSetTy &EntrySections,
                                        SectionSetTy &LiveSet);
  bool getEntrySections(SectionSetTy &EntrySections);
  void stripSections(SectionSetTy &S, bool CommonSectionsOnly);
  bool treatSymbolAsEntry(ResolveInfo *R) const;

  bool markSectionReferenced(Section *InputSection) {
    return ReferencedSections.insert(InputSection).second;
  }
  bool isSectionReferenced(Section *InputSection) const {
    return ReferencedSections.contains(InputSection);
  }

  // Add sections marked with SHF_GNU_RETAIN flag to entrySections.
  // Sections marked with SHF_GNU_RETAIN flag should be treated
  // as an entry section.
  void addRetainSections(SectionSetTy &EntrySections);

private:
  /// Maps each section to the sections it can reach directly.
  SectionReachedListMap Reachability;

  /// Sections reachable from the entry sections.
  SectionListTy ReferencedSections;

  LinkerConfig &Config;
  const GNULDBackend &Backend;
  Module &LinkModule;
};

} // namespace eld

#endif
