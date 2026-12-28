//===- CreateScriptProgramHeaders.hpp -------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

// TODO : remove the common parts and make them as private functions.
bool GNULDBackend::createScriptProgramHdrs() {
  Module &LinkModule = getModule();
  LinkerScript &script = LinkModule.getScript();
  uint64_t VMA = 0x0, PMA = 0x0;
  bool HasError = false;
  bool DisconnectLMAFromVMA = false;
  bool PreviousSectionStartedSegment = false;
  // The Load segment of the current section being iterated.
  ELFSegment *CurrentLoadSegment = nullptr;
  ELFSection *LastAllocSection = nullptr;
  std::vector<ELFSegment *> SegmentsForSection;
  ELFSection *PreviousSection = nullptr;
  SectionMap::OutputSectionEntryDescList::iterator OutputSectionIt,
      OutputSectionsBegin, OutputSectionsEnd;
  bool HasInterpreter = false;
  // Dot symbol.
  LDSymbol *DotSymbol = LinkModule.getNamePool().findSymbol(".");

  ELFSection *InterpreterSection = script.getSectionMap().find(".interp");
  if (InterpreterSection && InterpreterSection->getSize())
    HasInterpreter = true;

  addTargetSpecificSegments();

  auto AssignFileHeader = [&] {
    // Assign fileheader / program header to the segment.
    for (auto &Phdr : script.getPhdrList()) {
      if (Phdr->getPhdrSpec().hasFileHdr()) {
        SegmentsByOutputSection[getEhdr()->getOutputSection()].push_back(
            ScriptSegmentsByName[Phdr->getPhdrSpec().getName()]);
      }
    }
  };

  auto AssignProgramHeader = [&] {
    for (auto &Phdr : script.getPhdrList()) {
      if (Phdr->getPhdrSpec().hasPhdr()) {
        SegmentsByOutputSection[getPhdr()->getOutputSection()].push_back(
            ScriptSegmentsByName[Phdr->getPhdrSpec().getName()]);
      }
    }
    const ELFSegment *PhdrLoadSegment =
        getLoadSegmentForOutputSection(getPhdr()->getOutputSection());
    const ELFSegment *EhdrInLoadSegment =
        getLoadSegmentForOutputSection(getEhdr()->getOutputSection());
    if (EhdrInLoadSegment && !PhdrLoadSegment)
      SegmentsByOutputSection[getPhdr()->getOutputSection()].push_back(
          ScriptSegmentsByName[EhdrInLoadSegment->getSpec()->getName()]);
  };

  auto ResetLayoutState = [&](OutputSectionEntry *OS = nullptr) {
    // Reset the state, and start from beginning.
    OutputSectionsBegin = script.getSectionMap().getOutputSections().begin();
    OutputSectionsEnd = script.getSectionMap().getOutputSections().end();
    OutputSectionIt = OutputSectionsBegin;
    DisconnectLMAFromVMA = false;
    LastAllocSection = nullptr;
    PreviousSectionStartedSegment = false;
    if (OS) {
      for (auto &seg : SegmentsByOutputSection[OS])
        seg->clear();
    }
    for (auto &seg : ScriptSegmentsByName)
      seg.getValue()->clear();
    if (ELFSection *ProgramHeader = getPhdr())
      ProgramHeader->setSize(getELFSegmentTable().size() * getOnePhdrSize());
    NoLoadSections.clear();
    resetNewSectionsAddedToLayout();
    VMA = getImageBase(HasInterpreter, false);
    InitialImageVMA = VMA;
    // Set initial dot symbol value.
    DotSymbol->setValue(VMA);

    {
      eld::RegisterTimer T("Evaluate Script Assignments", "Establish Layout",
                           getConfig().getOptions().printTimingStats());
      evaluateBeforeSectionsAssignments(/*evaluateAsserts=*/false);
    }
  };

  ResetLayoutState();

  // OVERLAY member placement (see CreateProgramHeaders.hpp) is not
  // implemented in this PHDRS-driven layout path. Rather than silently
  // laying out overlay members incorrectly, diagnose it as unsupported.
  for (OutputSectionIt = OutputSectionsBegin;
       OutputSectionIt != OutputSectionsEnd; ++OutputSectionIt) {
    if ((*OutputSectionIt)->getOverlayDesc()) {
      getConfig().raise(Diag::error_overlay_not_supported_with_phdrs);
      return true;
    }
  }
  OutputSectionIt = OutputSectionsBegin;

  while (OutputSectionIt != OutputSectionsEnd) {
    bool ShouldSetLMA = false;

    bool IsStartOfSegment = false;

    bool CurrentSectionIsDebug = false;

    ELFSection *CurrentSection = (*OutputSectionIt)->getSection();

    bool IsCurAllocSection = CurrentSection->isAlloc();

    //
    // Add file header to layout, if it is not present.
    //
    if (isEhdrNeeded() && !isEhdrInLayout()) {
      addFileHeaderToLayout();
      AssignFileHeader();
    }

    //
    // Add program header to layout, if it is not present.
    //
    if (isPhdrNeeded() && !isPhdrInLayout()) {
      addProgramHeaderToLayout();
      AssignProgramHeader();
    }

    //
    // If there were new sections added, reset and resume
    //
    if (isNewSectionsAddedToLayout()) {
      ResetLayoutState();
      continue;
    }

    bool IsNoLoad =
        ((*OutputSectionIt)->getProlog().getType() == OutputSectDesc::NOLOAD);

    bool HasVMARegion = false;
    bool HasLMARegion = false;
    bool HasFixedLMA = false;

    if (IsNoLoad)
      CurrentSection->setType(llvm::ELF::SHT_NOBITS);

    // Skip ehdr and phdr if the linker configuration does not
    // need file header and program header to be loaded
    if (!isEhdrNeeded() && CurrentSection == getEhdr()) {
      ++OutputSectionIt;
      continue;
    }

    if (!isPhdrNeeded() && CurrentSection == getPhdr()) {
      ++OutputSectionIt;
      continue;
    }

    bool IsRelocationSection = false;
    if (CurrentSection->isRelocationSection())
      IsRelocationSection = true;

    if (!IsCurAllocSection && IsRelocationSection) {
      ++OutputSectionIt;
      continue;
    }

    for (auto &seg : SegmentsByOutputSection[*OutputSectionIt]) {
      if (seg->empty() && seg->isLoadSegment()) {
        CurrentLoadSegment = seg;
        IsStartOfSegment = true;
      }
    }

    if ((!IsCurAllocSection) && CurrentSection->getSize())
      CurrentSectionIsDebug = true;

    std::optional<uint64_t> ScriptVMA;
    bool ShouldAlign = true;
    // If the output section specified a VMA value.
    if ((*OutputSectionIt)->getProlog().hasVMA()) {
      (*OutputSectionIt)->getProlog().getVMA().evaluateAndRaiseError();
      ScriptVMA = (*OutputSectionIt)->getProlog().getVMA().result();
      if (IsCurAllocSection)
        DotSymbol->setValue(*ScriptVMA);
      if ((*OutputSectionIt)->getEpilog().hasRegion() &&
          (*OutputSectionIt)
              ->getEpilog()
              .getRegion()
              .containsVMA(ScriptVMA.value())) {
        HasVMARegion = true;
      }
      // If the output section descriptor has an alignment specified
      // honor the alignment specified, the alignment would have been
      // reflected in the section alignment.
      // The linker doesn't align the section if there was no alignment
      // specified for the output section but a "VMA" was specified.
      if (!(*OutputSectionIt)->getProlog().hasAlign())
        ShouldAlign = false;
    }

    // If we find that a section is specified with an address
    if (auto Address =
            getConfig().getOptions().sectionStart(CurrentSection->getName())) {
      VMA = *Address;
      ScriptVMA = VMA;
      if (IsCurAllocSection)
        DotSymbol->setValue(VMA);
    }

    // Check if the user specified MEMORY
    if ((*OutputSectionIt)->getEpilog().hasRegion() && !ScriptVMA) {
      ScriptMemoryRegion &R = (*OutputSectionIt)->getEpilog().getRegion();
      VMA = R.getVirtualAddr();
      if (IsCurAllocSection)
        DotSymbol->setValue(VMA);
      HasVMARegion = true;
    }
    if (CurrentSectionIsDebug || (*OutputSectionIt)->isDiscard()) {
      // Use addr=0; restore dot after evaluateAssignments resets it to 0.
      uint64_t SavedDot = DotSymbol->getValue();
      CurrentSection->setAddr(0);
      CurrentSection->setPaddr(0);
      evaluateAssignments(*OutputSectionIt);
      DotSymbol->setValue(SavedDot);
      evaluatePostOutputSectionAssignments(*OutputSectionIt);
      ++OutputSectionIt;
      continue;
    }

    if (CurrentSection->isFixedAddr()) {
      VMA = CurrentSection->getAddr();
      if (IsCurAllocSection)
        DotSymbol->setValue(VMA);
    }

    // Get the value from the dot value.
    VMA = DotSymbol->getValue();

    if (ShouldAlign)
      alignAddress(VMA, CurrentSection->getAddrAlign());

    // Check if the segment has a LMA address that is set.
    if (IsStartOfSegment) {
      if (CurrentLoadSegment->hasFixedLMA()) {
        HasFixedLMA = true;
        DisconnectLMAFromVMA = true;
      }
    }

    // check if the physical address is being set, otherwise if
    // if this is the first section and the VMA was forced then
    // set PMA = VMA. For all sections following the first section
    // PMA will be calculated separately below
    if ((*OutputSectionIt)->getProlog().hasLMA()) {
      ShouldSetLMA = true;
      DisconnectLMAFromVMA = true;
    }

    // Check if the user specified MEMORY for LMA
    if ((*OutputSectionIt)->getEpilog().hasLMARegion()) {
      HasLMARegion = true;
      DisconnectLMAFromVMA = true;
    }

    // Adjust the offset with VMA.
    if (PreviousSection && (!ShouldSetLMA || !HasLMARegion || !HasFixedLMA) &&
        DisconnectLMAFromVMA) {
      // if PMA was previously defined but not for this section then increment
      // this PMA by the the previous physical address and the VMA offset
      // if this not the start of a new segment.
      if (!PreviousSectionStartedSegment)
        PMA = PreviousSection->getPAddr() + (VMA - PreviousSection->getAddr());
    } else {
      PMA = VMA;
    }

    if (CurrentSection->isFixedAddr() && (VMA != CurrentSection->getAddr())) {
      getConfig().raise(Diag::cannot_set_at_address)
          << CurrentSection->getName();
      HasError = true;
    }

    CurrentSection->setAddr(VMA);

    if (ShouldSetLMA) {
      (*OutputSectionIt)->getProlog().getLMA().evaluateAndRaiseError();
      PMA = (*OutputSectionIt)->getProlog().getLMA().result();
    } else if (HasVMARegion || HasLMARegion) {
      ScriptMemoryRegion &R = (*OutputSectionIt)->getEpilog().getLMARegion();
      PMA = R.getPhysicalAddr(*OutputSectionIt);
      if (!(*OutputSectionIt)->getProlog().hasAlignWithInput()) {
        // Apply alignment to LMA when there is no explicit AT> region, or when
        // the script explicitly requested alignment via ALIGN() in the section
        // description. Natural input-section alignment is suppressed with AT>
        // because the LMA region cursor is authoritative in that case.
        bool ExplicitAlign = (*OutputSectionIt)->getProlog().hasAlign();
        if (!HasLMARegion || ExplicitAlign)
          if (CurrentSection->getAddrAlign() > 0 &&
              VMA % CurrentSection->getAddrAlign() == 0)
            alignAddress(PMA, CurrentSection->getAddrAlign());
      }
    } else if (HasFixedLMA) {
      // If the current segment has a fixed LMA address, then
      CurrentLoadSegment->getFixedLMA()->evaluateAndRaiseError();
      PMA = CurrentLoadSegment->getFixedLMA()->result();
    } else {
      // Only align LMA if VMA is also aligned to prevent
      // LMA/VMA divergence when user sets unaligned address
      if (CurrentSection->getAddrAlign() > 0 &&
          VMA % CurrentSection->getAddrAlign() == 0)
        alignAddress(PMA, CurrentSection->getAddrAlign());
    }

    CurrentSection->setPaddr(PMA);
    evaluateAssignments(*OutputSectionIt);

    if (HasVMARegion)
      (*OutputSectionIt)
          ->getEpilog()
          .getRegion()
          .addOutputSectionVMA(*OutputSectionIt);
    // Only update the LMA region cursor when it is a distinct region
    if (!ShouldSetLMA && HasLMARegion)
      (*OutputSectionIt)
          ->getEpilog()
          .getLMARegion()
          .addOutputSectionLMA(*OutputSectionIt);
    if (!getConfig().getDiagEngine()->diagnose()) {
      return false;
    }
    CurrentSection->setWanted(CurrentSection->isWantedInOutput() ||
                              CurrentSection->getSize());
    if (CurrentSection->isWanted()) {
      changeSymbolsFromAbsoluteToGlobal(*OutputSectionIt);
      if (PreviousSectionStartedSegment)
        PreviousSectionStartedSegment = false;
    } else if (IsStartOfSegment)
      PreviousSectionStartedSegment = true;

    // Do not advance layout state for TBSS. TBSS occupies no file space and
    // does not advance the dot counter, so letting it update PreviousSection or
    // LastAllocSection would cause the next real section to be placed
    // relative to a phantom boundary.
    if (CurrentSection->isAlloc() && !CurrentSection->isTBSS())
      LastAllocSection = CurrentSection;
    if (!CurrentSection->isTBSS())
      PreviousSection = CurrentSection;

    if (IsNoLoad)
      NoLoadSections.push_back(CurrentSection);

    // Add sections for the segment.
    for (auto &seg : SegmentsByOutputSection[*OutputSectionIt]) {
      // If there is a VMA assigned for the section,
      // lets just add the section.
      if (CurrentSection->isWanted() || CurrentSection->isWantedInOutput() ||
          (ScriptVMA && ScriptVMA.value())) {
        seg->append(*OutputSectionIt);
        // Always update segment flags, including for TBSS, so that a segment
        // containing only TBSS sections gets the correct p_flags (PF_R|PF_W).
        // Skipping this for TBSS would leave a PHDRS-defined TLS segment with
        // p_flags=0 when no other section in that segment updates the flags.
        seg->updateFlagPhdr(getSegmentFlag(CurrentSection->getFlags()));
      }
      if (seg->isLoadSegment() && !getConfig().getOptions().isOMagic())
        seg->setAlign(getABIPageSize());
      else
        seg->setAlign(seg->getMaxSectionAlign());
    }

    // Evaluate Assignments at the end of the output section.
    evaluatePostOutputSectionAssignments(*OutputSectionIt);
    CurrentSection->setWanted(CurrentSection->isWantedInOutput() ||
                              CurrentSection->getSize());
    if (!getConfig().getDiagEngine()->diagnose()) {
      return false;
    }

    ++OutputSectionIt;
  }

  for (auto *seg : getELFSegmentTable().getSegmentRange()) {
    // Handle empty segments
    if (!seg->size()) {
      if (seg->isLoadSegment() && !getConfig().getOptions().isOMagic())
        seg->setAlign(getABIPageSize());
      else
        seg->setAlign(getConfig().getTargetOptions().is32Bits() ? 4 : 8);
    }
  }

  evaluateTargetSymbolsBeforeRelaxation();

  return HasError;
}
