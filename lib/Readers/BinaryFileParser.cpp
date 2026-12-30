//===- BinaryFileParser.cpp------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/BinaryFileParser.h"
#include "eld/Core/Module.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Input/ObjectFile.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Object/SectionMap.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

eld::Expected<void> BinaryFileParser::parseFile(InputFile &File) {
  LayoutInfo *Layout = getModule().getLayoutInfo();
  if (Layout)
    Layout->recordInputActions(LayoutInfo::Load, File.getInput());
  ELFSection *DataSection = createDataSection(File);
  ObjectFile *ObjFile = llvm::cast<ObjectFile>(&File);
  ObjFile->addSection(DataSection);
  addDescriptionSymbols(File, DataSection);
  // Binary files carry no architecture flags. Explicitly set flags to 0.
  if (getModule().getLinker()->getBackend())
    getModule().getBackend().getInfo().checkFlags(0, &File, false);
  return {};
}

ELFSection *BinaryFileParser::createDataSection(InputFile &File) {
  SectionMap &Sections = getModule().getScript().getSectionMap();
  ELFSection *DataSection = Sections.createELFSection(
      ".data", LinkerSectionKind::Regular, llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*EntSize=*/0);
  DataSection->setInputFile(&File);
  // Binary format file data must not be garbage-collected.
  Sections.addEntrySection(*DataSection);

  // Create and add fragment
  llvm::StringRef Contents = File.getContents();
  Fragment *DataFragment = make<RegionFragment>(
      Contents, DataSection, Fragment::Type::Region, /*Align=*/8);
  DataSection->addFragmentAndUpdateSize(DataFragment);
  return DataSection;
}

std::string BinaryFileParser::getSymbolPrefix(const InputFile &File) const {
  std::string Prefix =
      "_binary_" + File.getInput()->decoratedPath(/*showAbsolute=*/false);
  for (char &Ch : Prefix)
    if (!llvm::isAlnum(Ch))
      Ch = '_';
  return Prefix;
}

void BinaryFileParser::addDescriptionSymbols(InputFile &File,
                                             ELFSection *DataSection) {
  IRBuilder &Builder = *getModule().getIRBuilder();
  std::string SymbolPrefix = getSymbolPrefix(File);
  LDSymbol *StartSymbol = Builder.addSymbol(
      File, SymbolPrefix + "_start", ResolveInfo::Type::Object,
      ResolveInfo::Define, ResolveInfo::Binding::Global,
      /*size=*/0, /*value=*/0, DataSection, ResolveInfo::Visibility::Default,
      /*isPostLTOPhase=*/0, /*idx=*/0, /*idx=*/0);
  LDSymbol *EndSymbol =
      Builder.addSymbol(File, SymbolPrefix + "_end", ResolveInfo::Type::Object,
                        ResolveInfo::Define, ResolveInfo::Binding::Global,
                        /*size=*/0, /*value=*/DataSection->getSize(),
                        DataSection, ResolveInfo::Visibility::Default,
                        /*isPostLTOPhase=*/0, /*idx=*/1, /*idx=*/0);
  LDSymbol *SizeSymbol = Builder.addSymbol(
      File, SymbolPrefix + "_size", ResolveInfo::Type::Object,
      ResolveInfo::Define, ResolveInfo::Binding::Absolute, /*size=*/0,
      /*value=*/DataSection->getSize(), DataSection,
      ResolveInfo::Visibility::Default,
      /*isPostLTOPhase=*/0, /*idx=*/2, /*idx=*/llvm::ELF::SHN_ABS);

  // Binary format input file symbols shouldn't be garbage-collected!
  StartSymbol->setShouldIgnore(false);
  EndSymbol->setShouldIgnore(false);
  SizeSymbol->setShouldIgnore(false);
}
