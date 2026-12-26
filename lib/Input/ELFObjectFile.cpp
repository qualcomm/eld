//===- ELFObjectFile.cpp---------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/DebugInfo/DWARF/DWARFContext.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/MemoryBuffer.h"

using namespace eld;

ELFObjectFile::ELFObjectFile(Input *I, DiagnosticEngine *DiagEngine)
    : ELFFileBase(I, DiagEngine, InputFile::ELFObjFileKind) {
  if (I->getSize())
    Contents = I->getFileContents();
}

void ELFObjectFile::createDWARFContext(bool Is32Bit) {
  if (DebugSections.empty())
    return;

  llvm::StringMap<std::unique_ptr<llvm::MemoryBuffer>> sectionsByName;
  uint32_t debugSectionIndex = 0;
  for (Section *section : getSections()) {
    llvm::StringRef sectionName = section->getName();
    sectionName = sectionName.substr(sectionName.find_first_not_of("._z"));
    if (!sectionName.starts_with("debug"))
      continue;
    sectionsByName[sectionName] = std::move(DebugSections[debugSectionIndex++]);
  }

  ASSERT(debugSectionIndex == DebugSections.size(),
         "Debug Sections size mismatch");

  llvm::Expected<std::unique_ptr<llvm::DWARFContext>> context =
      llvm::DWARFContext::create(sectionsByName, Is32Bit ? 4 : 8);

  if (!context) {
    llvm::consumeError(context.takeError());
    return;
  }
  DWARFContext = std::move(*context);
}

void ELFObjectFile::populateDebugSections() {
  for (const Section *S : getSections()) {
    llvm::StringRef SectionName = S->getName();
    SectionName = SectionName.substr(SectionName.find_first_not_of("._z"));
    if (!SectionName.starts_with("debug"))
      continue;
    DebugSections.push_back(llvm::MemoryBuffer::getMemBuffer(
        llvm::dyn_cast<ELFSection>(S)->getContents(), /*BufferName*/ "",
        /*RequiresNullTerminator*/ false));
  }
}

void ELFObjectFile::addSectionAnnotation(const ELFSection &Section,
                                         const std::string &Annotation) {
  SectionAnnotationsBySection[&Section].push_back(Annotation);
}

bool ELFObjectFile::hasSectionAnnotations(const ELFSection &Section) const {
  auto entry = SectionAnnotationsBySection.find(&Section);
  return entry != SectionAnnotationsBySection.end() && !entry->second.empty();
}

llvm::ArrayRef<std::string>
ELFObjectFile::getSectionAnnotations(const ELFSection &Section) const {
  auto entry = SectionAnnotationsBySection.find(&Section);
  if (entry == SectionAnnotationsBySection.end())
    return {};
  return entry->second;
}
