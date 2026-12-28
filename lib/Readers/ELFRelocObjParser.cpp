//===- ELFRelocObjParser.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/ELFRelocObjParser.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/TimingFragment.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/PluginAPI/Expected.h"
#include "eld/Readers/ELFReaderBase.h"
#include "eld/Readers/TimingSection.h"
#include "eld/Readers/TimingSlice.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/Support/Utils.h"
#include "eld/Target/GNULDBackend.h"

using namespace eld;

ELFRelocObjParser::ELFRelocObjParser(LinkerConfig &LinkConfig, Module &Mod)
    : Config(LinkConfig), LinkModule(Mod) {}

eld::Expected<uint16_t> ELFRelocObjParser::getMachine(InputFile &File) {
  eld::Expected<std::unique_ptr<ELFReaderBase>> expReader =
      ELFReaderBase::Create(Config, LinkModule, File);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);
  std::unique_ptr<ELFReaderBase> ELFReader = std::move(expReader.value());
  return ELFReader->getMachine();
}

eld::Expected<bool> ELFRelocObjParser::parseFile(InputFile &File,
                                                 bool &ELFOverriddenWithBC) {
  eld::Expected<std::unique_ptr<ELFReaderBase>> expReader =
      ELFReaderBase::Create(Config, LinkModule, File);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);

  std::unique_ptr<ELFReaderBase> ELFReader = std::move(expReader.value());

  auto expCompatibility = ELFReader->isCompatible();
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expCompatibility);
  if (!expCompatibility.value())
    return false;

  PluginManager &PM = LinkModule.getPluginManager();
  if (!PM.callVisitInputHook(File))
    return false;

  ELFReader->recordInputActions();

  bool IsPostLTOPhase = LinkModule.isPostLTOPhase();
  eld::Expected<bool> expReadSectHeaders = readSectionHeaders(*ELFReader);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSectHeaders);
  if (!expReadSectHeaders.value())
    return false;

  ELFOverriddenWithBC =
      !IsPostLTOPhase &&
      LinkModule.getLinker()->getObjLinker()->overrideELFObjectWithBitCode(
          &File);

  if (ELFOverriddenWithBC)
    return true;

  eld::Expected<bool> expReadSections = readSections(*ELFReader);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSections);
  if (!expReadSections.value())
    return false;
  {
    eld::RegisterTimer T("Read symbols from object files", "Symbol Resolution",
                         Config.getOptions().printTimingStats());
    eld::Expected<bool> expReadSymbols = ELFReader->readSymbols();
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadSymbols)
    if (!expReadSymbols.value())
      return false;
  }
  if (IsPostLTOPhase)
    ELFReader->setPostLTOCommonSymbolsOrigin();

  eld::Expected<bool> expReadGroups = readGroups(*ELFReader);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadGroups);
  if (!expReadGroups.value())
    return false;

  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readSectionHeaders(ELFReaderBase &ELFReader) {
  return ELFReader.readSectionHeaders();
}

eld::Expected<bool> ELFRelocObjParser::readSections(ELFReaderBase &ELFReader) {
  eld::RegisterTimer T("Read Sections", "Link Summary",
                       Config.getOptions().printTimingStats());
  InputFile *File = ELFReader.getInputFile();
  GNULDBackend &Backend = LinkModule.getBackend();

  if (LinkModule.getPrinter()->traceFiles())
    Config.raise(Diag::trace_file) << File->getInput()->decoratedPath();
  ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(File);
  llvm::SmallVector<MergeStringFragment *, 0> mergeStrFragments;

  // FIXME: We create section headers (ELFSection) for each section header.
  // We do not need to create section header for group sections that are to
  // be ignored. Should we defer creating ELFSection objects for group sections
  // until we have determined which group sections are to be kept?
  for (Section *section : EObj->getSections()) {
    if (!section || section->isBitcode())
      continue;

    ELFSection *S = llvm::cast<ELFSection>(section);
    Backend.mayWarnSection(S);

    switch (S->getKind()) {
    case LinkerSectionKind::Group: {
      eld::Expected<bool> expReadGroupSection = readGroupSection(ELFReader, S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadGroupSection);
    } break;
    case LinkerSectionKind::LinkOnce: {
      auto expReadLinkOnceSection = readLinkOnceSection(ELFReader, S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadLinkOnceSection);
    } break;
    case LinkerSectionKind::Relocation: {
      ASSERT(S->getLink() != nullptr, "");
      size_t linkIndex = S->getLink()->getIndex();
      ELFSection *linkSect = EObj->getELFSection(linkIndex);
      if (!linkSect || linkSect->isIgnore()) {
        // FIXME: Are group sections always before relocation sections in
        // section order sequence? If not, then we can not know here if a
        // section would be set to Ignore later on.

        // Relocation sections of group members should also be part of the
        // group. Thus, if the associated member sections are ignored, the
        // related relocations should be also ignored.
        S->setKind(LinkerSectionKind::Ignore);
      }
      break;
    }
    /** normal sections **/
    // FIXME: support Version Kind
    case LinkerSectionKind::Version:
    // FIXME: support GCCExceptTable Kind
    case LinkerSectionKind::GCCExceptTable:
    /** Fall through **/
    case LinkerSectionKind::Regular:
    case LinkerSectionKind::EhFrame:
    case LinkerSectionKind::SFrame:
    case LinkerSectionKind::Note:
    case LinkerSectionKind::MetaData: {
      if (S->isCompressed()) {
        eld::Expected<bool> expReadCompressedSection =
            ELFReader.readCompressedSection(S);
        ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadCompressedSection);
      } else if (!Backend.readSection(*File, S)) {
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::err_cannot_read_section,
                                    {S->getName().str()}));
      }
    } break;
    case LinkerSectionKind::MergeStr: {
      if (S->isCompressed()) {
        eld::Expected<bool> expReadCompressedSection =
            ELFReader.readCompressedSection(S);
        ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadCompressedSection);
      }
      addMergeStringSection(S, mergeStrFragments);
    } break;
    case LinkerSectionKind::Debug: {
      eld::Expected<bool> expReadDebugSect = readDebugSection(ELFReader, S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadDebugSect);
    } break;
    case LinkerSectionKind::Timing: {
      eld::Expected<bool> expTimingSection = readTimingSection(ELFReader, S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expTimingSection);
    } break;
    /** target dependent sections **/
    case LinkerSectionKind::StackNote:
    case LinkerSectionKind::GNUProperty:
    case LinkerSectionKind::Target: {
      if (S->isNoteGNUStack() && S->isCode() &&
          !Config.getOptions().hasStackSet() &&
          !Config.getOptions().getNoGnuStack())
        Config.raise(Diag::warn_execstack) << File->getInput()->decoratedPath();
      if (!Backend.readSection(*File, S)) {
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::err_cannot_read_target_section,
                                    {S->getName().str()}));
      }
      break;
    }
    // ignore
    case LinkerSectionKind::Null:
    case LinkerSectionKind::NamePool:
    case LinkerSectionKind::Ignore:
      continue;

    case LinkerSectionKind::Discard: {
      eld::Expected<bool> expReadDiscardSection =
          readDiscardSection(ELFReader, S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadDiscardSection);
    } break;
    // warning
    case LinkerSectionKind::EhFrameHdr:
    default: {
      Config.raise(Diag::warn_illegal_input_section)
          << S->getName() << File->getInput()->decoratedPath();
      break;
    }
    }
    if (Config.getOptions().isSectionTracingRequested() &&
        Config.getOptions().traceSection(S))
      Config.raise(Diag::read_section)
          << S->getDecoratedName(Config.getOptions())
          << File->getInput()->decoratedPath()
          << utility::toHex(S->getAddrAlign()) << utility::toHex(S->getSize())
          << ELFSection::getELFPermissionsStr(S->getFlags());
  }
  EObj->populateDebugSections();

  auto expReadMergeStrings =
      readMergeStringSections(Config, LinkModule, *File, mergeStrFragments);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadMergeStrings);
  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readLinkOnceSection(ELFReaderBase &ELFReader,
                                       ELFSection *S) {
  GNULDBackend &Backend = LinkModule.getBackend();
  bool IsPostLTOPhase = LinkModule.isPostLTOPhase();
  InputFile *File = ELFReader.getInputFile();
  LayoutInfo *Layout = LinkModule.getLayoutInfo();

  Module::GroupSignatureMap &signatures = LinkModule.getSignatureMap();
  bool exist = true;

  llvm::StringRef signatureName =
      Saver.save(S->getSignatureForLinkOnceSection());
  auto R = signatures.find(signatureName);
  if (R == signatures.end()) {
    exist = false;
    ResolveInfo *info = make<ResolveInfo>(signatureName);
    signatures[signatureName] = make<ObjectReader::GroupSignatureInfo>(info, S);
    info->setResolvedOrigin(ELFReader.getInputFile());
  }

  ObjectReader::GroupSignatureInfo *signatureInfo = signatures[signatureName];

  if (IsPostLTOPhase && exist) {
    ELFSection *oldSect = signatureInfo->getSection();
    oldSect->setKind(LinkerSectionKind::Ignore);
    signatureInfo->getInfo()->setResolvedOrigin(ELFReader.getInputFile());
    signatureInfo->setSection(S);
    if (Layout)
      Layout->recordSection(oldSect, File);
    exist = false;
  }

  if (!exist) {
    if (S->getName().starts_with(".gnu.linkonce.wi")) {
      S->setKind(LinkerSectionKind::Debug);
      if (Config.getOptions().getStripDebug())
        S->setKind(LinkerSectionKind::Ignore);
      else {
        if (!Backend.readSection(*File, S))
          return std::make_unique<plugin::DiagnosticEntry>(
              plugin::DiagnosticEntry(Diag::err_cannot_read_section,
                                      {S->getName().str()}));
      }
    } else {
      S->setKind(LinkerSectionKind::Regular);
      if (!Backend.readSection(*File, S)) {
        return std::make_unique<plugin::DiagnosticEntry>(
            plugin::DiagnosticEntry(Diag::err_cannot_read_section,
                                    {S->getName().str()}));
      }
    }
  } else {
    if (Layout)
      Layout->recordSection(S, File);
    S->setKind(LinkerSectionKind::Ignore);
  }
  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readGroupSection(ELFReaderBase &ELFReader, ELFSection *S) {
  InputFile *File = ELFReader.getInputFile();

  eld::Expected<uint32_t> expGroupFlag = ELFReader.getGroupFlag(S);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expGroupFlag);
  uint32_t groupFlag = expGroupFlag.value();

  // Only GRP_COMDAT flag is supported, in addition to no flags at all.
  if (groupFlag & ~llvm::ELF::GRP_COMDAT)
    return std::make_unique<plugin::DiagnosticEntry>(
        Diag::error_group_flags,
        std::vector<std::string>{
            S->getName().str(), utility::toHex(S->getIndex()),
            File->getInput()->decoratedPath(), utility::toHex(groupFlag)});

  eld::Expected<ResolveInfo *> expGroupSignature =
      ELFReader.computeGroupSignature(S);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expGroupSignature);
  ResolveInfo *groupSignature = expGroupSignature.value();

  bool alreadyExist = false;
  ObjectReader::GroupSignatureInfo *signatureInfo = nullptr;
  if (groupFlag & llvm::ELF::GRP_COMDAT) {
    Module::GroupSignatureMap &signatures = LinkModule.getSignatureMap();
    auto R = signatures.find(groupSignature->getName());
    if (R != signatures.end()) {
      alreadyExist = true;
      signatureInfo = R->second;
    } else {
      signatureInfo = make<ObjectReader::GroupSignatureInfo>(groupSignature, S);
      signatures[groupSignature->getName()] = signatureInfo;
    }
  }

  bool IsPostLTOPhase = LinkModule.isPostLTOPhase();
  ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(File);

  if (IsPostLTOPhase && alreadyExist && EObj->isLTOObject()) {
    InputFile &oldInput = *(signatureInfo->getInfo()->getResolvedOrigin());
    // FIXME: Shouldn't oldInput.isBitcode() be an assert instead?
    if (oldInput.isBitcode()) {
      signatureInfo->getInfo()->setResolvedOrigin(File);
      signatureInfo->setSection(S);
      alreadyExist = false;
    }
  }

  bool PartialLinking = Config.isLinkPartial();
  LayoutInfo *Layout = LinkModule.getLayoutInfo();

  eld::Expected<std::vector<uint32_t>> expIndices =
      ELFReader.getGroupMemberIndices(S);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expIndices);
  for (uint32_t index : expIndices.value()) {
    ELFSection *groupMemberSect = EObj->getELFSection(index);
    if (!groupMemberSect)
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::idx_sect_not_found,
          {std::to_string(index), EObj->getInput()->decoratedPath()}));

    // Discard member sections, if the group is preempted.
    if (alreadyExist) {
      groupMemberSect->setKind(LinkerSectionKind::Ignore);
      if (Layout)
        Layout->recordSection(groupMemberSect, EObj);
    } else {
      // Otherwise, record group members, only if linking a relocatable.
      if (PartialLinking)
        S->addSectionsToGroup(groupMemberSect);
    }
  }

  // Group sections must only be added to output image for partial links.
  if (!alreadyExist && PartialLinking) {
    GNULDBackend &Backend = LinkModule.getBackend();
    if (!Backend.readSection(*File, S))
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::err_cannot_read_section, {S->getName().str()}));
    EObj->addSectionGroup(S);
  }

  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readDebugSection(ELFReaderBase &ELFReader, ELFSection *S) {
  GNULDBackend &Backend = LinkModule.getBackend();
  InputFile *File = ELFReader.getInputFile();

  if (Config.getOptions().getStripDebug()) {
    S->setKind(LinkerSectionKind::Ignore);
  } else {
    // FIXME: Why don't we call GNULDBackend::readSection when S is compressed?
    if (S->isCompressed()) {
      eld::Expected<bool> expReadCompressed =
          ELFReader.readCompressedSection(S);
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadCompressed);
    } else if (!Backend.readSection(*File, S)) {
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::err_cannot_read_section, {S->getName().str()}));
    }
  }
  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readTimingSection(ELFReaderBase &ELFReader, ELFSection *S) {
  InputFile *File = ELFReader.getInputFile();
  ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(File);

  llvm::StringRef TimingSectionData =
      File->getSlice(S->getOffset(), S->getSize());
  EObj->setTimingSection(make<TimingSection>(Config.getDiagEngine(),
                                             TimingSectionData, S->getSize(),
                                             S->getFlags(), File));
  TimingSection *TimingSection = EObj->getTimingSection();
  if (Config.getPrinter()->isVerbose()) {
    for (const Fragment *TF : TimingSection->getFragmentList()) {
      const TimingSlice *t =
          llvm::dyn_cast<TimingFragment>(TF)->getTimingSlice();
      Config.raise(Diag::reading_timing_data)
          << t->getModuleName() << std::to_string(t->getBeginningOfTime())
          << std::to_string(t->getDuration())
          << File->getInput()->decoratedPath();
    }
  }
  GNULDBackend &Backend = LinkModule.getBackend();
  if (!Backend.readSection(*File, S)) {
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::err_cannot_read_target_section, {S->getName().str()}));
  }
  return true;
}

eld::Expected<bool>
ELFRelocObjParser::readDiscardSection(ELFReaderBase &ELFReader, ELFSection *S) {
  GNULDBackend &Backend = LinkModule.getBackend();
  InputFile *File = ELFReader.getInputFile();

  // Discarded sections will be read, but it will be discarded in the final
  // output.
  Config.raise(Diag::discarding_section)
      << S->getName() << File->getInput()->decoratedPath();
  if (!Backend.readSection(*File, S)) {
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::err_cannot_read_section, {S->getName().str()}));
  }
  if (S->getName() == ".note.qc.reloc.section.map")
    Config.raise(Diag::discard_reloc_section_map)
        << File->getInput()->decoratedPath();
  return true;
}

eld::Expected<bool> ELFRelocObjParser::readGroups(ELFReaderBase &ELFReader) {
  InputFile *File = ELFReader.getInputFile();

  if (!Config.isLinkPartial())
    return true;
  ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(File);
  for (Section *S : EObj->getELFSectionGroupSections()) {
    eld::Expected<bool> expReadOneGroup =
        ELFReader.readOneGroup(llvm::cast<ELFSection>(S));
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadOneGroup);

    if (!expReadOneGroup.value())
      return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
          Diag::err_cannot_read_section, {S->getName().str()}));
  }
  return true;
}

eld::Expected<bool> ELFRelocObjParser::readRelocations(InputFile &File) {
  eld::Expected<std::unique_ptr<ELFReaderBase>> expReader =
      ELFReaderBase::Create(Config, LinkModule, File);
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReader);

  std::unique_ptr<ELFReaderBase> ELFReader = std::move(expReader.value());

  ELFObjectFile *EObj = llvm::cast<ELFObjectFile>(ELFReader->getInputFile());
  for (ELFSection *S : EObj->getRelocationSections()) {
    if (S->isIgnore() || S->isDiscard())
      continue;
    eld::Expected<bool> expReadRelocSect = ELFReader->readRelocationSection(S);
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(expReadRelocSect);
    if (!expReadRelocSect.value())
      return false;
  }
  return true;
}
