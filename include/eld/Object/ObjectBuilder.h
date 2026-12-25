//===- ObjectBuilder.h-----------------------------------------------------===//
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

#ifndef ELD_OBJECT_OBJECTBUILDER_H
#define ELD_OBJECT_OBJECTBUILDER_H
#include "eld/Input/ObjectFile.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/PluginAPI/SectionIteratorPlugin.h"
#include "llvm/Support/DataTypes.h"
#include <mutex>
#include <string>
#include <unordered_set>

namespace ELD {
class LinkerWrapper;
} // namespace ELD
namespace eld {

class ELFSection;
class Fragment;
struct MergeableString;
class MergeStringFragment;
struct MergeableConstant;
class MergeDataFragment;
class GNULDBackend;
class Input;
class LinkerConfig;
class Module;
class OutputSectionEntry;
class Relocation;
class RelocData;
class SectionMap;
/** \class ObjectBuilder
 *  \brief ObjectBuilder recieve ObjectAction and build the eld::Module.
 */
class ObjectBuilder {
public:
  ObjectBuilder(LinkerConfig &PConfig, Module &PTheModule);

  ELFSection *createSection(const std::string &SectionName,
                            LinkerSectionKind Kind, uint32_t Type,
                            uint32_t Flags, uint32_t Alignment = 0x0);

  ELFSection *mergeSection(GNULDBackend &Backend, ELFSection *InputSection);

  /// moveSection - move the fragment of Source to Destination section data.
  bool moveSection(ELFSection *Source, ELFSection *Destination);

  /// MoveIntoOutputSection - move the fragment of Source to Destination section
  /// data.
  bool moveIntoOutputSection(ELFSection *Source, ELFSection *Destination);

  LinkerConfig &getConfig() { return ThisConfig; }

  void assignInputFromOutput(eld::InputFile *Obj);

  void assignInputFromOutputLegacy(eld::InputFile *Obj);

  void assignOutputSections(std::vector<InputFile *> Inputs, bool);

  /// Update section mappings for pending section overrides associated with the
  /// LinkerWrapper LW. If LW is nullptr, then update section mappings all the
  /// pending section overrides.
  void reAssignOutputSections(const plugin::LinkerWrapper *LW);

  bool initializePluginsAndProcess(const std::vector<eld::InputFile *> &Inputs,
                                   plugin::Plugin::Type T);

  void doPluginIterateSections(eld::InputFile *Obj, plugin::PluginBase *P);

  bool doPluginOutputSectionsIterate(plugin::PluginBase *P);

  void printStats();

  Module &getModule() { return ThisModule; }

  void updateSectionFlags(ELFSection *Destination, ELFSection *Source);

  void mayChangeSectionTypeOrKind(ELFSection *, ELFSection *) const;

  void mergeStrings(MergeStringFragment *F, OutputSectionEntry *O);
  void mergeConstants(MergeDataFragment *F, OutputSectionEntry *O);

private:
  bool shouldSkipMergeSection(ELFSection *, const OutputSectionEntry *) const;

  bool shouldCreateNewSection(ELFSection *, ELFSection *) const;

  void traceMergeStrings(const MergeableString *From,
                         const MergeableString *To) const;
  void traceMergeConstants(const MergeableConstant *From,
                           const MergeableConstant *To) const;

  /// Assigns output sections to internal common sections.
  bool assignOutputSectionsToCommonSymbols();

  // -------------------- Linker Script Caching Support -----------------

  /// Returns input sections on which linker script rule-matching needs to be
  /// performed.
  std::vector<Section *> getInputSectionsForRuleMatching(ObjectFile *ObjFile);

  /// (try to) Match section S using cache.
  ///
  /// Returns true if section is matched using cache-file; Otherwise returns
  /// false.

private:
  LinkerConfig &ThisConfig;
  Module &ThisModule;
  std::mutex Mutex;
  bool HasLinkerScript;
};

} // namespace eld

#endif
