//===- ObjectReader.h------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_READERS_OBJECTREADER_H
#define ELD_READERS_OBJECTREADER_H
#include "eld/Readers/Section.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

namespace eld {

class Module;
class InputFile;

/** \class ObjectReader
 *  \brief ObjectReader provides an common interface for different object
 *  formats.
 */
class ObjectReader {
protected:
  ObjectReader() = default;

public:
  // Group Signature Info.
  class GroupSignatureInfo {
  public:
    GroupSignatureInfo(ResolveInfo *Info, ELFSection *Section)
        : Signature(Info), GroupSection(Section) {}

    void setSection(ELFSection *Section) { GroupSection = Section; }

    void setInfo(ResolveInfo *Info) { Signature = Info; }

    ELFSection *getSection() const { return GroupSection; }

    ResolveInfo *getInfo() const { return Signature; }

  private:
    ResolveInfo *Signature;
    ELFSection *GroupSection;
  };
  virtual ~ObjectReader() = default;

  virtual bool readHeader(InputFile &File, bool IsPostLTOPhase = false) = 0;

  virtual bool readSymbols(InputFile &File, bool IsPostLTOPhase = false) = 0;

  virtual bool readSections(InputFile &File, bool IsPostLTOPhase = false) = 0;

  virtual bool readGroup(InputFile &File, bool IsPostLTOPhase) { return true; }

  /// readRelocations - read relocation sections
  ///
  /// This function should be called after symbol resolution.
  virtual bool readRelocations(InputFile &File) = 0;
};

} // namespace eld

#endif
