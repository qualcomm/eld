//===- CreateProgramHeaders.hpp -------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

/// createProgramHdrs - base on output sections to create the program headers
bool GNULDBackend::createProgramHdrs() {
  Module &LinkModule = getModule();
  LinkerScript &script = LinkModule.getScript();
  uint64_t vma = 0x0, pma = 0x0;
  bool Is64Bit = config().getTargetOptions().is64Bits();
  ELFSection *PreviousSection = nullptr;
  bool DisconnectLMAFromVMA = false;
  bool PreviousSectionNeedsNewSegment = false;
  bool ShouldLoadFileHeader = false;

  uint32_t CurrentFlags, PreviousFlags = 0x0;
  std::string CurrentMemoryRegion, PreviousMemoryRegion;
  ELFSegment *LoadSegment = nullptr;
  ELFSegment *NoteSegment = nullptr;
  OutputSectionEntry *PreviousOutputSection = nullptr;
  SectionMap::OutputSectionEntryDescList::iterator OutputSectionIt,
      OutputSectionsBegin, OutputSectionsEnd;
  OutputSectionsBegin = script.sectionMap().outputSections().begin();
  OutputSectionsEnd = script.sectionMap().outputSections().end();
  bool HasError = false;
  const bool linkerScriptHasSectionsCommand =
      script.linkerScriptHasSectionsCommand();
  uint64_t SegmentAlignment = abiPageSize();
  ReservedSegmentCount = 0;

  const bool linkerScriptHasMemoryCommand = script.hasMemoryCommand();

  if (linkerScriptHasMemoryCommand)
    clearMemoryRegions();

  // Support for PT_GNU_RELRO.
  llvm::DenseMap<OutputSectionEntry *, ELFSegment *> RelroSegmentsBySection;

  // Setup alignment and check for layout consistency if TLS is used
  bool seenTLS = setupTLS();
  if (!config().getDiagEngine()->diagnose())
    return false;

  // If PHDRS are specified and the segment tables are empty
  // lets create the program headers as defined by the script
  if (script.phdrsSpecified()) {
    if (elfSegmentTable().empty())
      HasError = createSegmentsFromLinkerScript();
    if (HasError)
      return HasError;
    HasError = createScriptProgramHdrs();
    return HasError;
  }

  elfSegmentTable().clear();
  SegmentsByOutputSection.clear();
  NoteSegmentsByOutputSection.clear();

  ELFSegment *ProgramHeaderSegment = nullptr;

  bool NeedsProgramHeaders = false;
  bool HasInterpreter = false;

  ELFSection *InterpreterSection = script.sectionMap().find(".interp");
  if (InterpreterSection && InterpreterSection->size()) {
    HasInterpreter = true;
    NeedsProgramHeaders = true;
    ProgramHeaderSegment = make<ELFSegment>(llvm::ELF::PT_PHDR);
    elfSegmentTable().addSegment(ProgramHeaderSegment);
    // If program header was in layout, add it to the PHDR segment
    // if it is present
    if (isPhdrInLayout()) {
      ELFSection *ProgramHeader = getPhdr();
      ProgramHeaderSegment->append(ProgramHeader->getOutputSection());
      ProgramHeaderSegment->updateFlag(
          getSegmentFlag(ProgramHeader->getFlags()));
      ProgramHeaderSegment->setAlign(ProgramHeader->getAddrAlign());
    }
    ++ReservedSegmentCount;
  }

  ELFSection *dynamic = script.sectionMap().find(".dynamic");
  ELFSection *eh_frame_hdr = script.sectionMap().find(".eh_frame_hdr");
  ELFSection *sframe = script.sectionMap().find(".sframe");

  ELFSegment *RelroSegment = nullptr;
  NeedsProgramHeaders = seenTLS;
  bool hasSFrameHdr = config().getOptions().hasSFrameHdr();

  // If there is PT_DYNAMIC, or PT_TLS or PT_GNU_EH_FRAME or PT_GNU_SFRAME
  // load the program header, as the loader goes through the segments to do
  // the corresponding work.
  if ((dynamic && dynamic->size()) || (eh_frame_hdr && eh_frame_hdr->size()) ||
      (hasSFrameHdr && sframe && sframe->size()))
    NeedsProgramHeaders = true;

  // check if we need save a space for elf header + phdr
  NeedsProgramHeaders = getInfo().needEhdr(
      LinkModule, linkerScriptHasSectionsCommand, NeedsProgramHeaders);

  if (!linkerScriptHasSectionsCommand && config().isSharedLibraryOrPIE())
    NeedsProgramHeaders = true;

  if (!linkerScriptHasSectionsCommand && NeedsProgramHeaders)
    ShouldLoadFileHeader = true;

  if (dynamic && dynamic->size())
    ++ReservedSegmentCount;

  // make PT_GNU_EH_FRAME
  if (eh_frame_hdr && eh_frame_hdr->size())
    ++ReservedSegmentCount;

  // make PT_GNU_SFRAME
  if (hasSFrameHdr && sframe && sframe->size())
    ++ReservedSegmentCount;

  if (seenTLS)
    ++ReservedSegmentCount;

  // make PT_GNU_STACK
  ELFSection *noteGNUStack = nullptr;
  bool needStackSegment = false;
  uint32_t gnuStackFlag = 0x0;
  if (config().getOptions().hasStackSet()) {
    needStackSegment = true;
    if (config().getOptions().hasExecStack())
      gnuStackFlag = llvm::ELF::PF_X;
  } else if (getInfo().processNoteGNUSTACK()) {
    noteGNUStack = script.sectionMap().find(".note.GNU-stack");
    if (noteGNUStack) {
      // Linker need discard this section
      noteGNUStack->setOffset(0);
      needStackSegment = true;
      if (0 != (llvm::ELF::SHF_EXECINSTR & noteGNUStack->getFlags()))
        gnuStackFlag = llvm::ELF::PF_X;
    }
  }
  if (needStackSegment)
    ++ReservedSegmentCount;

  // This flag is used to control if we want to add a section to the RELRO
  // segment. If we found that a non-RELRO section follows a RELRO section
  // we want to immediately disable adding new sections to the RELRO segment, as
  // the RELRO segment needs to be contiguous.
  bool AllowRelroSections = true;

  uint64_t ImageStartVMA = 0;

  LDSymbol *DotSymbol = LinkModule.getNamePool().findSymbol(".");

  auto ResetLayoutState = [&]() {
    OutputSectionsBegin = script.sectionMap().outputSections().begin();
    OutputSectionsEnd = script.sectionMap().outputSections().end();
    OutputSectionIt = OutputSectionsBegin;
    PreviousFlags = 0;
    PreviousSection = nullptr;
    PreviousOutputSection = nullptr;
    PreviousMemoryRegion = "";
    if (linkerScriptHasMemoryCommand)
      clearMemoryRegions();
    if (ELFSection *ProgramHeader = getPhdr())
      ProgramHeader->setSize(elfSegmentTable().size() * getOnePhdrSize() +
                             (numReservedSegments() * getOnePhdrSize()));
    // Reset VMA.
    ImageStartVMA = getImageBase(HasInterpreter, ShouldLoadFileHeader);
    InitialImageVMA = ImageStartVMA;
    DotSymbol->setValue(ImageStartVMA);
    DotSymbol->setValue(ImageStartVMA);
    DisconnectLMAFromVMA = false;
    NoLoadSections.clear();
    resetNewSectionsAddedToLayout();
    AllowRelroSections = true;

    {
      eld::RegisterTimer T("Evaluate Script Assignments", "Establish Layout",
                           config().getOptions().printTimingStats());
      evaluateBeforeSectionsAssignments(/*evaluateAsserts=*/false);
    }
  };

  ResetLayoutState();

  auto SeparateKind = config().getOptions().getSeparateSegmentKind();
  bool ShouldSeparate =
      !linkerScriptHasSectionsCommand &&
      (SeparateKind != GeneralOptions::SeparateSegmentKind::None);

  auto ShouldPageAlignSegment = [&](bool IsExec) {
    if (config().getOptions().alignSegmentsToPage())
      return true;
    if (!ShouldSeparate)
      return false;
    if (SeparateKind == GeneralOptions::SeparateSegmentKind::Loadable)
      return true;
    if (!PreviousOutputSection)
      return false;
    auto PrevSegIt = SegmentsByOutputSection.find(PreviousOutputSection);
    if (PrevSegIt == SegmentsByOutputSection.end() || PrevSegIt->second.empty())
      return false;
    bool PrevExec = (PrevSegIt->second.front()->getFlag() & llvm::ELF::PF_X);
    return PrevExec != IsExec;
  };

  if (ShouldLoadFileHeader)
    setNeedEhdr();

  if (NeedsProgramHeaders)
    setNeedPhdr();

  uint64_t maxSize = 0;
  while (OutputSectionIt != OutputSectionsEnd) {
    bool NeedsLoadSegment = false;
    bool NeedsNoteSegment = false;
    // Handle AT
    bool ShouldSetLMA = false;
    // Handle MEMORY with VMA region
    bool HasVMARegion = false;
    // Handle explicit LMA specified with
    // LMA region
    bool HasLMARegion = false;

    bool CurrentSectionIsDebug = false;

    ELFSection *CurrentSection = (*OutputSectionIt)->getSection();

    bool isCurAlloc = CurrentSection->isAlloc();

    //
    // Add file header to layout, if it is not present.
    //
    if (!isEhdrInLayout())
      addFileHeaderToLayout();

    //
    // Add program header to layout, if it is not present.
    //
    if (!isPhdrInLayout())
      addProgramHeaderToLayout();

    //
    // If there were new sections added, reset and resume
    //
    if (isNewSectionsAddedToLayout()) {
      ResetLayoutState();
      continue;
    }

    bool isPrevRelRO = config().getOptions().hasRelro() && PreviousSection &&
                       isRelROSection(PreviousSection);

    bool isCurRelRO = config().getOptions().hasRelro() && CurrentSection &&
                      isRelROSection(CurrentSection);

    bool IsNoLoad =
        ((*OutputSectionIt)->prolog().type() == OutputSectDesc::NOLOAD);

    if (IsNoLoad)
      CurrentSection->setType(llvm::ELF::SHT_NOBITS);

    // Skip ehdr and phdr if the linker configuration does not
    // need file header and program header to be loaded
    if (!isEhdrNeeded() && CurrentSection == getEhdr()) {
      ++OutputSectionIt;
      continue;
    }

    CurrentSection->setWanted(CurrentSection->wantedInOutput() ||
                              CurrentSection->size());

    if (!isPhdrNeeded() && CurrentSection == getPhdr()) {
      ++OutputSectionIt;
      continue;
    }

    if ((!isCurAlloc) && CurrentSection->isWanted())
      CurrentSectionIsDebug = true;

    // Linker script overriding below.
    std::optional<uint64_t> ScriptVMA;
    bool ShouldAlign = true;

    OverlayDesc *overlay = (*OutputSectionIt)->getOverlayDesc();
    bool isOverlayMember = overlay != nullptr;
    bool isFirstOverlayMember =
        isOverlayMember && overlay->getFirstOverLayMember() == *OutputSectionIt;
    bool isLastOverlayMember =
        isOverlayMember && overlay->getLastOverLayMember() == *OutputSectionIt;
    OutputSectionEntry *previousOverlayMember =
        isOverlayMember ? overlay->getPreviousMember(*OutputSectionIt)
                        : nullptr;

    // Each OVERLAY block tracks its own largest member independently, so
    // reset when starting a new overlay to support multiple OVERLAY blocks
    // in the same linker script.
    if (isFirstOverlayMember)
      maxSize = 0;

    // The first member of a new OVERLAY starts a new load-address range.
    // Otherwise it could be merged with the preceding load segment.
    if (isFirstOverlayMember && PreviousOutputSection &&
        PreviousOutputSection->getOverlayDesc() != overlay)
      NeedsLoadSegment = true;

    // OVERLAY members share one VMA, while their LMAs are consecutive. The
    // member output-section descriptors intentionally have no VMA/LMA
    // prologue; those values belong to the enclosing OverlayDesc.
    if (isOverlayMember) {
      if (overlay->hasStart()) {
        // Evaluate only for the first member
        if (isFirstOverlayMember)
          overlay->start()->evaluateAndRaiseError();

        ScriptVMA = overlay->start()->result();
      } else if (isFirstOverlayMember) {
        // With no explicit start, the overlay begins at the current dot.
        ScriptVMA = DotSymbol->value();
      } else {
        // With no explicit start, all members use the first member's VMA,
        // including when that member is empty and therefore does not become
        // the global previous section.
        ScriptVMA = overlay->getFirstSection()->addr();
      }
      if (isCurAlloc) {
        DotSymbol->setValue(*ScriptVMA);
        maxSize = std::max(maxSize, CurrentSection->size());
      }
      ShouldAlign = false;
    }

    // If the output section specified a VMA value.
    if ((*OutputSectionIt)->prolog().hasVMA()) {
      (*OutputSectionIt)->prolog().vma().evaluateAndRaiseError();
      // If the output section descriptor has an alignment specified
      // honor the alignment specified, the alignment would have been
      // reflected in the section alignment.
      // The linker doesn't align the section if there was no alignment
      // specified for the output section but a "VMA" was specified.
      if (!(*OutputSectionIt)->prolog().hasAlign())
        ShouldAlign = false;
      ScriptVMA = (*OutputSectionIt)->prolog().vma().result();
      if (isCurAlloc)
        DotSymbol->setValue(*ScriptVMA);
      if ((*OutputSectionIt)->epilog().hasRegion() &&
          (*OutputSectionIt)
              ->epilog()
              .region()
              .containsVMA(ScriptVMA.value())) {
        HasVMARegion = true;
      }
    }

    // If we find that a section is specified with an address
    if (auto Address =
            config().getOptions().sectionStart(CurrentSection->name())) {
      vma = *Address;
      if (isCurAlloc)
        NeedsLoadSegment = true;
      if (isCurAlloc)
        DotSymbol->setValue(vma);
    }

    // Check if the user specified MEMORY
    if ((*OutputSectionIt)->epilog().hasRegion() && !ScriptVMA) {
      HasVMARegion = true;
      ScriptMemoryRegion &R = (*OutputSectionIt)->epilog().region();
      vma = R.getVirtualAddr();
      if (isCurAlloc)
        DotSymbol->setValue(vma);
    }

    if (CurrentSectionIsDebug || (*OutputSectionIt)->isDiscard()) {
      // Use addr=0; restore dot after evaluateAssignments resets it to 0.
      uint64_t SavedDot = DotSymbol->value();
      CurrentSection->setAddr(0);
      CurrentSection->setPaddr(0);
      evaluateAssignments(*OutputSectionIt);
      DotSymbol->setValue(SavedDot);
      evaluatePostOutputSectionAssignments(*OutputSectionIt);
      CurrentSection->setWanted(CurrentSection->wantedInOutput() ||
                                CurrentSection->size());
      ++OutputSectionIt;
      continue;
    }

    // Whatever the linker wants to set would go here.
    if (CurrentSection->isFixedAddr()) {
      vma = CurrentSection->addr();
      if (isCurAlloc)
        DotSymbol->setValue(vma);
    }

    // Get the value from the dot value.
    vma = DotSymbol->value();
    if (ShouldAlign)
      alignAddress(vma, CurrentSection->getAddrAlign());

    // check if the physical address is being set, otherwise if
    // if this is the first section and the VMA was forced then
    // set PMA = VMA. For all sections following the first section
    // PMA will be calculated separately below
    if (isOverlayMember) {
      DisconnectLMAFromVMA = true;
    } else if ((*OutputSectionIt)->prolog().hasLMA()) {
      ShouldSetLMA = true;
      DisconnectLMAFromVMA = true;
    }

    // Check if the user specified MEMORY for LMA
    if ((*OutputSectionIt)->epilog().hasLMARegion()) {
      HasLMARegion = true;
      DisconnectLMAFromVMA = true;
    }

    CurrentFlags = getSegmentFlag(CurrentSection->getFlags());
    bool CurIsExec = CurrentFlags & llvm::ELF::PF_X;

    if (linkerScriptHasMemoryCommand &&
        (*OutputSectionIt)->epilog().hasRegion())
      CurrentMemoryRegion = (*OutputSectionIt)->epilog().region().getName();

    // If the user specifies the linker to create a separate rosegment, do that.
    if (!config().getOptions().rosegment() || config().getOptions().isOMagic())
      CurrentFlags = (CurrentFlags & ~llvm::ELF::PF_X);

    if (config().getOptions().isOMagic())
      CurrentFlags = (CurrentFlags & ~llvm::ELF::PF_W);

    // TBSS sections occupy no file space and do not consume VMA at load time.
    // Skip flag-change and memory-region checks for TBSS so that a TBSS
    // section between two real sections does not trigger a spurious new
    // PT_LOAD segment.
    if (!CurrentSection->isTBSS()) {
      if ((CurrentFlags != PreviousFlags) && (isCurAlloc))
        NeedsLoadSegment = true;

      if (linkerScriptHasMemoryCommand &&
          (CurrentMemoryRegion != PreviousMemoryRegion))
        NeedsLoadSegment = true;
    }

    // If the current section is alloc section and if the previous section is
    // NOBITS and current is PROGBITS, we need to create a new segment.
    if (isCurAlloc && CurrentSection->isWanted()) {
      if ((CurrentFlags == PreviousFlags) &&
          handleBSS(PreviousSection, CurrentSection))
        NeedsLoadSegment = true;
    }

    // Calculate VMA offset
    int64_t VMAOffset = 0;
    // Adjust the offset with VMA.
    if (PreviousSection) {
      // Calculate VMA only if section is allocatable
      if (!NeedsLoadSegment && isCurAlloc) {
        // it's possible that the location counter was set with an address
        // which is less than the previous output section address + size, in
        // which case the VMAOffset should 0x0
        if (vma >= (PreviousSection->addr() + PreviousSection->size()))
          VMAOffset = vma - (PreviousSection->addr() + PreviousSection->size());
        else if (!CurrentSection->isTBSS())
          // Without program headers, we always create a new segment if the
          // previous address is larger than the current address. Calculating
          // the offsets is taken care automatically. The gnu linker may choose
          // to place the sections in decreasing order of addresses and later
          // decide to sort it as is done in CreateScriptProgramheaders.
          // TODO: raise an error to see LMA needs to be assigned.
          // Skip for TBSS: its VMA does not advance the dot counter, so a
          // comparison against the stale PreviousSection is meaningless.
          NeedsLoadSegment = true;

        // If Program headers are not specified and the vma difference is big
        // lets create a PT_LOAD to adjust the offset.
        // Skip for TBSS: it shares VMA with the previous section and the large
        // gap check is meaningless against the stale PreviousSection pointer.
        if ((std::abs(VMAOffset) > (int64_t)SegmentAlignment) &&
            (!CurrentSection->isTBSS()))
          NeedsLoadSegment = true;
      }
    }
    // create a PT_LOAD if the pma and vma are decoupled
    bool createNewSegmentDueToLMADifference = false;
    if ((ShouldSetLMA || HasLMARegion) && (pma != vma) && (isCurAlloc) &&
        !NeedsLoadSegment) {
      // This will allow us to enter the condition that a PT_LOAD would need to
      // be created, since pma is not equal vma.
      NeedsLoadSegment = true;
      // Lets set a boolean flag to indicate that a new segment is being
      // requested because of VMA and PMA are not equal. Linker is going to
      // later decide, if this new segment was really needed.
      createNewSegmentDueToLMADifference = true;
    }

    // If we dont have a load segment created, create a PT_LOAD.
    if (!LoadSegment)
      NeedsLoadSegment = true;

    bool sectionHasLoadSeg = false;
    bool sectionHasNoteSeg = false;
    bool newSegmentCreated = false;

    if (SegmentsByOutputSection.find(*OutputSectionIt) !=
        SegmentsByOutputSection.end()) {
      LoadSegment = SegmentsByOutputSection[*OutputSectionIt].front();
      sectionHasLoadSeg = true;
    }

    if (isCurAlloc && (NeedsLoadSegment || PreviousSectionNeedsNewSegment)) {
      bool ShouldPageAlign = ShouldPageAlignSegment(CurIsExec);
      if (ShouldPageAlign)
        alignAddress(vma, SegmentAlignment);
      if (CurrentSection->isFixedAddr() && (vma != CurrentSection->addr())) {
        config().raise(Diag::cannot_set_at_address) << CurrentSection->name();
        HasError = true;
      }
      CurrentSection->setAddr(vma);
      // Handle setting LMA and alignment of LMA
      // Explicitly align LMA to make the code easy to read
      if (isOverlayMember) {
        // Only the first member consumes OVERLAY AT(...); later members are
        // consecutive in load memory.
        if (isFirstOverlayMember) {
          if (overlay->hasLMA()) {
            overlay->lma()->evaluateAndRaiseError();
            pma = overlay->lma()->result();
          } else {
            // No explicit AT(): LMA defaults to VMA.
            pma = vma;
          }
        } else {
          pma = previousOverlayMember->getSection()->pAddr() +
                previousOverlayMember->getSection()->size();
        }
      } else if (ShouldSetLMA) {
        (*OutputSectionIt)->prolog().lma().evaluateAndRaiseError();
        pma = (*OutputSectionIt)->prolog().lma().result();
      } else if (HasVMARegion || HasLMARegion) {
        ScriptMemoryRegion &R = (*OutputSectionIt)->epilog().lmaRegion();
        pma = R.getPhysicalAddr(*OutputSectionIt);
        if (!(*OutputSectionIt)->prolog().hasAlignWithInput()) {
          bool explicitAlign = (*OutputSectionIt)->prolog().hasAlign();
          if (!HasLMARegion || explicitAlign)
            alignAddress(pma, CurrentSection->getAddrAlign());
        }
      } else if (!PreviousSection || !DisconnectLMAFromVMA) {
        pma = vma;
        // Only align LMA if VMA is also aligned
        if (vma % CurrentSection->getAddrAlign() == 0)
          alignAddress(pma, CurrentSection->getAddrAlign());
      } else if ((PreviousSectionNeedsNewSegment) && (!DisconnectLMAFromVMA)) {
        // If the LMA and VMA are disconnected, the physical address should
        // always be taken as the difference of the current virtual address
        // minus the previous virtual address.
        pma = PreviousSection->pAddr() + PreviousSection->size();
        // Only align LMA if VMA is also aligned
        if (vma % CurrentSection->getAddrAlign() == 0)
          alignAddress(pma, CurrentSection->getAddrAlign());
      } else {
        VMAOffset = vma - (PreviousSection->addr() + PreviousSection->size());
        pma = PreviousSection->pAddr() + PreviousSection->size() + VMAOffset;
        if (CurrentSection->getAddrAlign() > 0 &&
            vma % CurrentSection->getAddrAlign() == 0)
          alignAddress(pma, CurrentSection->getAddrAlign());
      }

      // FIXME : remove this option alignSegmentsToPage
      // Handle the case without any linker scripts,
      if (ShouldPageAlign)
        alignAddress(pma, SegmentAlignment);

      CurrentSection->setPaddr(pma);
      if (createNewSegmentDueToLMADifference) {
        if (pma == vma)
          NeedsLoadSegment = false;
        else {
          int64_t PMAOffset = 0;
          if (pma >= (PreviousSection->pAddr() + PreviousSection->size())) {
            PMAOffset =
                pma - (PreviousSection->pAddr() + PreviousSection->size());
            if (vma >= (PreviousSection->addr() + PreviousSection->size()))
              VMAOffset =
                  vma - (PreviousSection->addr() + PreviousSection->size());
            if (PMAOffset == VMAOffset)
              NeedsLoadSegment = false;
          }
        }
      }
      evaluateAssignments(*OutputSectionIt);
      CurrentSection->setWanted(CurrentSection->wantedInOutput() ||
                                CurrentSection->size());
      if (HasVMARegion)
        (*OutputSectionIt)
            ->epilog()
            .region()
            .addOutputSectionVMA(*OutputSectionIt);
      // Only update the LMA region cursor when it is a distinct region.
      // When VMA and LMA share a region, addOutputSectionVMA already
      // advanced the cursor.
      if (!ShouldSetLMA && HasLMARegion)
        (*OutputSectionIt)
            ->epilog()
            .lmaRegion()
            .addOutputSectionLMA(*OutputSectionIt);
      if (!config().getDiagEngine()->diagnose()) {
        return false;
      }

      // The flag PreviousSectionNeedsNewSegment controls that if there was a
      // need to create a PT_LOAD segment but we determined that the size of the
      // section is 0, we set the flag and move on.
      // TBSS sections are also deferred: they never materialise into a real
      // PT_LOAD; the next non-TBSS section will re-evaluate segment creation
      // using the pre-TBSS PreviousSection pointer, which is correct because
      // TBSS does not advance the dot counter.
      if (!CurrentSection->isWanted() || CurrentSection->isTBSS())
        PreviousSectionNeedsNewSegment = true;
      else if (!sectionHasLoadSeg &&
               (NeedsLoadSegment ||
                (CurrentSection->addr() < PreviousSection->addr()))) {
        LoadSegment = make<ELFSegment>(
            llvm::ELF::PT_LOAD, getSegmentFlag(CurrentSection->getFlags()));
        elfSegmentTable().addSegment(LoadSegment);
        PreviousSectionNeedsNewSegment = false;
        newSegmentCreated = true;
      } else
        // If there was no segment created and the section is in the same load
        // segment.
        PreviousSectionNeedsNewSegment = false;
    } else {
      // If the previous section is a RELRO section and the current section is
      // not a RELRO section, move the non RELRO section to a new page, as the
      // dynamic linker will mprotect the page after dynamic relocation.
      // If this doesn't move to the next page, then any writes to the section
      // will incur a pagefault and crash!. If there is a linker script dont do
      // any of this, as the user may want to configure sections to be in the
      // same page. This is a difference between ELD and GNU linker. This is
      // done only if the previous section and the new section fall in the same
      // segment.
      //
      // .tbss is excluded even though !isCurRelRO is true for it: .tbss is a
      // virtual NOBITS TLS section with no file content that sits between
      // .tdata (RELRO) and .dynamic/.got (also RELRO) in section order.
      // Treating it as the end of the RELRO region would bump the VMA by a
      // page and permanently clear AllowRelroSections before .dynamic/.got are
      // processed, causing them to be excluded from PT_GNU_RELRO.
      if (AllowRelroSections && isPrevRelRO && !isCurRelRO &&
          !CurrentSection->isTBSS() && !linkerScriptHasSectionsCommand)
        vma += abiPageSize();
      if (CurrentSection->isFixedAddr() && (vma != CurrentSection->addr())) {
        config().raise(Diag::cannot_set_at_address) << CurrentSection->name();
        HasError = true;
      }
      if (ShouldAlign)
        alignAddress(vma, CurrentSection->getAddrAlign());
      CurrentSection->setAddr(vma);
      // FIXME : de-duplicate this case.
      if (isOverlayMember) {
        if (isFirstOverlayMember) {
          if (overlay->hasLMA()) {
            overlay->lma()->evaluateAndRaiseError();
            pma = overlay->lma()->result();
          } else {
            // No explicit AT(): LMA defaults to VMA.
            pma = vma;
          }
        } else {
          pma = previousOverlayMember->getSection()->pAddr() +
                previousOverlayMember->getSection()->size();
        }
      } else if (ShouldSetLMA) {
        (*OutputSectionIt)->prolog().lma().evaluateAndRaiseError();
        pma = (*OutputSectionIt)->prolog().lma().result();
      } else if (HasVMARegion || HasLMARegion) {
        ScriptMemoryRegion &R = (*OutputSectionIt)->epilog().lmaRegion();
        pma = R.getPhysicalAddr(*OutputSectionIt);
        if (!(*OutputSectionIt)->prolog().hasAlignWithInput()) {
          bool explicitAlign = (*OutputSectionIt)->prolog().hasAlign();
          if (!HasLMARegion || explicitAlign)
            alignAddress(pma, CurrentSection->getAddrAlign());
        }
      } else if (!PreviousSection || !DisconnectLMAFromVMA) {
        pma = vma;
        if (CurrentSection->getAddrAlign() > 0 &&
            vma % CurrentSection->getAddrAlign() == 0)
          alignAddress(pma, CurrentSection->getAddrAlign());
      } else {
        VMAOffset = vma - (PreviousSection->addr() + PreviousSection->size());
        pma = PreviousSection->pAddr() + PreviousSection->size() + VMAOffset;
        alignAddress(pma, CurrentSection->getAddrAlign());
      }
      CurrentSection->setPaddr(pma);
      evaluateAssignments(*OutputSectionIt);
      if (HasVMARegion)
        (*OutputSectionIt)
            ->epilog()
            .region()
            .addOutputSectionVMA(*OutputSectionIt);
      if (!ShouldSetLMA && HasLMARegion)
        (*OutputSectionIt)
            ->epilog()
            .lmaRegion()
            .addOutputSectionLMA(*OutputSectionIt);
      if (!config().getDiagEngine()->diagnose()) {
        return false;
      }
    }

    // Evaluate Assignments at end of output section.
    uint64_t DotBeforeAssignments = DotSymbol->value();
    evaluatePostOutputSectionAssignments(*OutputSectionIt);
    CurrentSection->setWanted(CurrentSection->wantedInOutput() ||
                              CurrentSection->size());

    // According to the specification, at the end of the overlay, the
    // location counter should be equal to the overlay base address plus
    // the size of the largest member seen in the overlay. Apply this right
    // after the last member is laid out, using that overlay's own base
    // (ScriptVMA), not whatever dot happens to be by the end of the whole
    // section list. However, respect explicit linker script assignments that
    // come after the overlay.
    if (isLastOverlayMember && isCurAlloc && ScriptVMA &&
        DotSymbol->value() == DotBeforeAssignments)
      DotSymbol->setValue(*ScriptVMA + maxSize);

    if (!config().getDiagEngine()->diagnose()) {
      return false;
    }
    // Append the section to the segment.
    if (LoadSegment && isCurAlloc) {
      if (!PreviousSectionNeedsNewSegment &&
          (NeedsLoadSegment || CurrentSection->isWanted())) {
        // Close the RELRO region when we reach the first genuinely non-RELRO
        // section after a RELRO section.  .tbss is excluded for the same
        // reason as the page-gap above: it is a virtual NOBITS TLS section
        // that appears between RELRO sections (.tdata and .dynamic/.got) in
        // section order but is not the true end of the RELRO region.
        if (isPrevRelRO && !isCurRelRO && !CurrentSection->isTBSS())
          AllowRelroSections = false;
        // Check if the current section is a NOTE section and create appropriate
        // NOTE segments.
        if (CurrentSection->getType() == llvm::ELF::SHT_NOTE) {
          NoteSegment = nullptr;
          if (NoteSegmentsByOutputSection.find(*OutputSectionIt) !=
              NoteSegmentsByOutputSection.end()) {
            NoteSegment = NoteSegmentsByOutputSection[*OutputSectionIt];
            sectionHasNoteSeg = true;
          }
          // If the current section has no NOTE segment, check if the previous
          // section had a note segment and check if we can reuse it.
          if (!sectionHasNoteSeg) {
            if (PreviousSection) {
              if (PreviousSection->getType() == llvm::ELF::SHT_NOTE &&
                  (CurrentSection->getFlags() == PreviousSection->getFlags()))
                NoteSegment =
                    NoteSegmentsByOutputSection[PreviousOutputSection];
            }
            // If there was no note segment that we can reuse, lets create one.
            if (!NoteSegment)
              NeedsNoteSegment = true;
          }
          // If for some reason, we create a new load segment, create a separate
          // segment for NOTE too.
          if (newSegmentCreated)
            NeedsNoteSegment = true;
          if (NeedsNoteSegment) {
            NoteSegment = make<ELFSegment>(
                llvm::ELF::PT_NOTE, getSegmentFlag(CurrentSection->getFlags()));
            elfSegmentTable().addSegment(NoteSegment);
            newSegmentCreated = true;
          }
          // Append the section to the NOTE segment.
          if (!sectionHasNoteSeg) {
            NoteSegment->append(*OutputSectionIt);
            NoteSegment->updateFlag(getSegmentFlag(CurrentSection->getFlags()));
            NoteSegmentsByOutputSection[*OutputSectionIt] = NoteSegment;
            NoteSegment->setAlign(NoteSegment->getMaxSectionAlign());
          }
        }
        if (isRelROSection(CurrentSection) && AllowRelroSections) {
          bool sectionHasRelROSegment = true;
          bool needRelRoSegment = false;
          if (RelroSegmentsBySection.find(*OutputSectionIt) ==
              RelroSegmentsBySection.end())
            sectionHasRelROSegment = false;
          if (!sectionHasRelROSegment && !RelroSegment)
            needRelRoSegment = true;
          if (needRelRoSegment) {
            RelroSegment =
                make<ELFSegment>(llvm::ELF::PT_GNU_RELRO,
                                 getSegmentFlag(CurrentSection->getFlags()));
            elfSegmentTable().addSegment(RelroSegment);
            newSegmentCreated = true;
          }
          // Append the section to the RELRO segment, if
          // this is the first section for the RELRO segment (or)
          // the previous section also was a RELRO section.
          if (!sectionHasRelROSegment &&
              (!RelroSegment->size() || isRelROSection(PreviousSection))) {
            RelroSegment->append(*OutputSectionIt);
            RelroSegment->updateFlag(
                getSegmentFlag(CurrentSection->getFlags()));
            RelroSegmentsBySection[*OutputSectionIt] = RelroSegment;
            RelroSegment->setAlign(RelroSegment->getMaxSectionAlign());
          }
        }
        // Do not update layout state for TBSS. TBSS occupies no file space
        // and its VMA is shared with the section that follows it. Advancing
        // PreviousSection/PreviousFlags/PreviousOutputSection/PreviousMemoryRegion
        // would make the next real section compare against a non existent
        // boundary, causing wrong segment splits and incorrect segment flags.
        if (!CurrentSection->isTBSS()) {
          PreviousSection = CurrentSection;
          PreviousFlags = CurrentFlags;
        }
        if (IsNoLoad)
          NoLoadSections.push_back(CurrentSection);
        if (!CurrentSection->isTBSS())
          PreviousOutputSection = (*OutputSectionIt);
        if (!CurrentSection->isTBSS() && !CurrentMemoryRegion.empty())
          PreviousMemoryRegion = CurrentMemoryRegion;
        // Do not let TBSS pollute the PT_LOAD flags: its SHF_WRITE would
        // incorrectly mark a text segment as writable.
        if (!CurrentSection->isTBSS())
          LoadSegment->updateFlag(getSegmentFlag(CurrentSection->getFlags()));
        changeSymbolsFromAbsoluteToGlobal(*OutputSectionIt);
        PreviousSectionNeedsNewSegment = false;
        if (!sectionHasLoadSeg) {
          SegmentsByOutputSection[*OutputSectionIt].push_back(LoadSegment);
          LoadSegment->append(*OutputSectionIt);
          // Set the PT_LOAD alignment.
          LoadSegment->setAlign(config().getOptions().isOMagic()
                                    ? LoadSegment->getMaxSectionAlign()
                                    : SegmentAlignment);
        }
        // Continue from beginning since we added a segment.
        if (newSegmentCreated) {
          ResetLayoutState();
          continue;
        }
      }
    }
    ++OutputSectionIt;
  }

  if (dynamic && dynamic->size()) {
    ELFSegment *DynamicSegment = make<ELFSegment>(
        llvm::ELF::PT_DYNAMIC, llvm::ELF::PF_R | llvm::ELF::PF_W);
    elfSegmentTable().addSegment(DynamicSegment);
    DynamicSegment->append(dynamic->getOutputSection());
    if (!DynamicSegment->getAlign())
      DynamicSegment->setAlign(Is64Bit ? 8 : 4);
  }

  if (InterpreterSection && InterpreterSection->size()) {
    ELFSegment *InterpreterSegment = make<ELFSegment>(llvm::ELF::PT_INTERP);
    elfSegmentTable().addSegment(InterpreterSegment);
    if (!InterpreterSegment->getAlign())
      InterpreterSegment->setAlign(1);
    InterpreterSegment->append(InterpreterSection->getOutputSection());
  }

  // make PT_GNU_EH_FRAME
  if (eh_frame_hdr && eh_frame_hdr->size()) {
    ELFSegment *EhFrameSegment = make<ELFSegment>(llvm::ELF::PT_GNU_EH_FRAME);
    elfSegmentTable().addSegment(EhFrameSegment);
    EhFrameSegment->append(eh_frame_hdr->getOutputSection());
  }

  // make PT_GNU_SFRAME
  if (hasSFrameHdr && sframe && sframe->size()) {
    ELFSegment *SFrameSegment = make<ELFSegment>(llvm::ELF::PT_GNU_SFRAME);
    elfSegmentTable().addSegment(SFrameSegment);
    SFrameSegment->append(sframe->getOutputSection());
  }

  // make PT_GNU_STACK
  if (needStackSegment) {
    ELFSegment *StackSegment =
        make<ELFSegment>(llvm::ELF::PT_GNU_STACK,
                         llvm::ELF::PF_R | llvm::ELF::PF_W | gnuStackFlag);
    if (noteGNUStack) {
      StackSegment->append(noteGNUStack->getOutputSection());
      StackSegment->setAlign(noteGNUStack->getAddrAlign());
    }
    elfSegmentTable().addSegment(StackSegment);
  }

  // Create PT_TLS segment
  if (seenTLS) {
    ELFSegment *TLSSegment = make<ELFSegment>(llvm::ELF::PT_TLS);
    for (auto &section : script.sectionMap().outputSections()) {
      ELFSection *S = section->getSection();
      if (S->isTLS() && S->isWanted())
        TLSSegment->append(section);
    }
    TLSSegment->setAlign(TLSSegment->getMaxSectionAlign());
    elfSegmentTable().addSegment(TLSSegment);
  }

  doCreateProgramHdrs();

  evaluateTargetSymbolsBeforeRelaxation();

  elfSegmentTable().sortSegments();

  return HasError;
}
