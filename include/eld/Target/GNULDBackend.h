//===- GNULDBackend.h------------------------------------------------------===//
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
#ifndef ELD_TARGET_GNULDBACKEND_H
#define ELD_TARGET_GNULDBACKEND_H
#include "eld/GarbageCollection/GarbageCollection.h"
#include "eld/LayoutMap/LayoutInfo.h"
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
#include "eld/Input/ELFDynObjectFile.h"
#endif
#include "eld/Fragment/GOT.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Readers/CommonELFSection.h"
#include "eld/Readers/ELFExecObjParser.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Readers/SymDefReader.h"
#include "eld/Script/Assignment.h"
#include "eld/Script/Expression.h"
#include "eld/Script/VersionScript.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/TargetInfo.h"
#include "eld/Writers/ELFObjectWriter.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/BinaryFormat/ELF.h"
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace eld {

class BuildIDFragment;
class DynamicFragment;
class DynStrFragment;
class DynSymFragment;
class BinaryFileParser;
class BitcodeReader;
class BranchIslandFactory;
class EhFrameHdr;
class EhFrameHdrSection;
class SFrameSection;
class ELFDynamic;
class ELFDynObjFileFormat;
class ELFExecFileFormat;
class InputFile;
class ELFObjectFileFormat;
class ELFSegmentFactory;
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
class GNUVerDefFragment;
class GNUVerNeedFragment;
#endif
class TargetInfo;
class Layout;
class LinkerConfig;
class LinkerScript;
class MemoryDesc;
class Module;
class ArchiveParser;
class ELFDynObjParser;
class ELFRelocObjParser;
class ELFExecObjParser;
class Relocation;
class ScriptMemoryRegion;
class StubFactory;
class SymDefReader;
class TimingFragment;
class OutputSectionEntry;

/** \class GNULDBackend
 *  \brief GNULDBackend provides a common interface for all GNU Unix-OS
 *  LDBackend.
 */
class GNULDBackend {
public:
  // Support for Fill Patterns.
  typedef struct PaddingT {
    Expression *Exp = nullptr;
    int64_t StartOffset = -1;
    int64_t EndOffset = -1;
  } PaddingT;

  struct SectionOffset {
    ELFSection *Sec = nullptr;
    uint64_t Offset = 0;
  };

  typedef std::tuple<ResolveInfo::Type, uint64_t, InputFile *> SymDefInfo;

  // Based on LinkerSectionKind to define basic section orders for ELF,
  // and refer gold linker to add more enumerations to handle Regular and
  // BSS kind
  enum SectionOrder {
    SHO_nullptr = 0,     // nullptr
    SHO_GROUP = 1,       // .group
    SHO_INTERP,          // .interp
    SHO_START,           // .start
    SHO_RO_NOTE,         // .note.ABI-tag, .note.gnu.build-id
    SHO_NAMEPOOL,        // *.hash, .dynsym, .dynstr
    SHO_RELOCATION,      // .rel.*, .rela.*
    SHO_REL_PLT,         // .rel.plt should come after other .rel.*
    SHO_INIT,            // .init
    SHO_PLT,             // .plt
    SHO_TEXT,            // .text
    SHO_FINI,            // .fini
    SHO_RO,              // .rodata
    SHO_EXCEPTION,       // .eh_frame_hdr, .eh_frame, .gcc_except_table
    SHO_TLS_DATA,        // .tdata
    SHO_TLS_BSS,         // .tbss
    SHO_RELRO_LOCAL,     // .data.rel.ro.local
    SHO_RELRO,           // .data.rel.ro,
    SHO_RELRO_LAST,      // last of relro.
    SHO_NON_RELRO_FIRST, // for x86 to adjust .got.plt if needed
    SHO_DATA,            // .data
    SHO_LARGE_DATA,      // .ldata
    SHO_RW_NOTE,         //
    SHO_SMALL_DATA,      // .sdata
    SHO_SMALL_BSS,       // .sbss
    SHO_BSS,             // .bss
    SHO_LARGE_BSS,       // .lbss
    SHO_UNDEFINED,       // default order
    SHO_SHSTRTAB = 0xF0, // .shstrtab
    SHO_SYMTAB,          // .symtab
    SHO_SYMTAB_SHNDX,    // .symtab_shndxr
    SHO_STRTAB           // .strtab
  };

  // The type of dynamic relocation supported by all backends.
  enum DynRelocType : uint8_t {
    DEFAULT,
    GLOB_DAT,
    JMP_SLOT,
    RELATIVE,
    WORD_DEPOSIT,
    TLSDESC_GLOBAL,
    TLSDESC_LOCAL,
    DTPMOD_LOCAL,
    DTPMOD_GLOBAL,
    DTPREL_LOCAL,
    DTPREL_GLOBAL,
    TPREL_LOCAL,
    TPREL_GLOBAL
  };

  GNULDBackend(LinkerConfig &Config, Module &LinkModule, TargetInfo *Info);

  virtual ~GNULDBackend();

  // -----  output sections  ----- //
  /// initStdSections - initialize standard sections of the output file.
  virtual eld::Expected<void> initStdSections();

  /// createOutputSection - helper to create and register an output section
  ELFSection *createOutputSection(llvm::StringRef Name, LinkerSectionKind Kind,
                                  uint32_t Type, uint32_t Flags,
                                  uint32_t Alignment);

  ELFSection *getShStrTab() const { return SectionNameTable; }
  ELFSection *getStrTab() const { return StringTableSection; }
  ELFSection *getSymTab() const { return SymbolTableSection; }
  ELFSection *getSymTabShndxr() const { return SymbolTableIndexSection; }

  Module &getModule() const { return LinkModule; }

  bool hasFatalError() const;

  LinkerConfig &getConfig() const;

  // adds dummy fragment with proper size note.qc.timing section
  void insertTimingFragmentStub();

  TimingFragment *getTimingFragment() const { return OutputTimingFragment; }

  DynStrFragment *getDynStrFragment() const { return DynamicStrings; }

  ELFSection *getDynStrSection() const { return DynamicStringSection; }

  DynSymFragment *getDynSymFragment() const { return DynamicSymbolFragment; }

  ELFSection *getDynSymSection() const { return DynamicSymbolSection; }

  DynamicFragment *getDynamicFragment() const { return DynamicSectionFragment; }

  ELFSection *getDynamicSection() const { return DynamicSection; }

  // -----  target symbols ----- //
  /// initStandardSymbols - initialize standard symbols.
  /// Some section symbols is undefined in input object, and linkers must set
  /// up its value. Take __init_array_begin for example. This symbol is an
  /// undefined symbol in input objects. ObjectLinker must finalize its value
  /// to the begin of the .init_array section, then relocation enties to
  /// __init_array_begin can be applied without emission of "undefined
  /// reference to `__init_array_begin'".
  virtual bool initStandardSymbols();

  /// finalizeSymbol - Linker checks symbol.reserved() if it's not zero,
  /// then it will ask backend to finalize the symbol value.
  /// @return ture - if backend set the symbol value sucessfully
  /// @return false - if backend do not recognize the symbol
  virtual bool finalizeSymbols() {
    return (finalizeStandardSymbols() && finalizeTargetSymbols());
  }

  /// finalizeStandardSymbols - set the value of standard symbols
  virtual bool finalizeStandardSymbols();

  /// finalizeTargetSymbols - set the value of target symbols
  virtual bool finalizeTargetSymbols() = 0;

  /// defineIRelativeRange - define the __rel[a]_iplt_start/__rel[a]_iplt_end
  /// range symbols. This must run before scanRelocations so
  /// that any GOT entries created for these symbols are populated with the
  /// correct symbol values.
  void defineIRelativeRange();

  /// finalizeIRelativeRange - set the values of the __rel[a]_iplt range symbols
  /// to bound the PLT relocation output section.
  void finalizeIRelativeRange();

  /// finalizeTLSSymbol - set the value of a TLS symbol
  virtual uint64_t finalizeTLSSymbol(LDSymbol *Symbol);

  virtual size_t sectionStartOffset() const;

  TargetInfo &getInfo() const { return *TargetDetails; }

  /// The name of a section type on this target, such as SHT_X86_64_UNWIND.
  llvm::StringRef getSectionTypeName(uint32_t Type) const;

  virtual Relocator *getRelocator() const = 0;

  bool hasTextRel() const { return HasTextRel; }

  bool hasStaticTLS() const { return HasStaticTLS; }

  virtual uint64_t getSectLink(const ELFSection *S) const;

  /// readSection - read a target dependent section
  virtual bool readSection(InputFile &Input, ELFSection *Section);

  virtual void mayWarnSection(ELFSection *Section) const;

  /// sizeShstrtab - compute the size of .shstrtab
  void sizeShstrtab();

  bool SetSymbolsToBeExported();

  virtual void sizeDynNamePools();

  virtual void initSymTab();

  virtual void sizeSymTab();

  virtual void sizeDynamic();

  void reserveDynamic();

  virtual void finalizeBeforeWrite();

  /// emitSection - emit target-dependent section data
  virtual eld::Expected<uint64_t> emitSection(ELFSection *Section,
                                              MemoryRegion &Region) const;

  /// emitRegNamePools - emit regular name pools - .symtab, .strtab
  virtual eld::Expected<void> emitRegNamePools(llvm::FileOutputBuffer &Output);

  void setHasStaticTLS(bool Enabled = true) { HasStaticTLS = Enabled; }

  /// getSectionOrder - compute the layout order of the section
  /// Layout calls this function to get the default order of the sectionHeader.
  /// If the sectionHeader.type() is LinkerSectionKind::Target, then
  /// getSectionOrder() will call getTargetSectionOrder().
  ///
  /// If targets favors certain order for general sections, please override
  /// this function.
  ///
  /// @see getTargetSectionOrder
  virtual unsigned int getSectionOrder(const ELFSection &SectionHeader) const;

  /// getTargetSectionOrder - compute the layout order of target section
  /// If the target favors certain order for the given gSectHdr, please
  /// override this function.
  ///
  /// By default, this function returns the maximun order, and sectionHeader
  /// will be the last section to be laid out.
  virtual unsigned int
  getTargetSectionOrder(const ELFSection &SectionHeader) const {
    return (unsigned int)-1;
  }

  /// elfSegmentTable - return the reference of the elf segment table
  ELFSegmentFactory &getELFSegmentTable() const;

  /// getCommonPageSize - the common page size of the target machine
  virtual uint64_t getCommonPageSize() const;

  /// getABIPageSize - the ABI page size of the target machine
  virtual uint64_t getABIPageSize() const;

  int64_t getSectionIdx(ELFSection *S) const;

  /// getSymbolIdx - get the symbol index of output static symbol table
  size_t getSymbolIdx(LDSymbol *Symbol, bool IgnoreUnknown = false) const;

  /// getDynSymbolIdx - get the symbol index of output dynamic symbol table
  size_t getDynSymbolIdx(LDSymbol *Symbol) const;

  /// Allocates common symbols. More precisely, create a section and
  /// a fragment for each common symbol in the link module.
  ///
  /// Each common symbol is allocated to a different internal input section
  /// of the name 'COMMON.${CommonSymbolName}'. No common symbols are
  /// allocated to the same internal input section. All common internal
  /// input sections are part of 'CommonSymbols' internal input file.
  virtual bool allocateCommonSymbols();

  virtual bool DoesOverrideMerge(ELFSection *InputSection) const {
    return false;
  }

  /// merge Input Sections
  virtual ELFSection *mergeSection(ELFSection *InputSection) { return nullptr; }

  /// setUpReachedSectionsForGC - set the reference between two sections for
  /// some special target sections. GC will set up the reference for the Regular
  /// and BSS sections. Backends can also set up the reference if need.
  virtual void setUpReachedSectionsForGC(
      GarbageCollection::SectionReachedListMap &SectReachedListMap) const {}

  /// readRelocation - read ELF32_Rel entry
  virtual bool readRelocation(const llvm::ELF::Elf32_Rel &Rel,
                              Relocation::Type &Type, uint32_t &SymbolIndex,
                              uint32_t &Offset) const;

  /// readRelocation - read ELF32_Rela entry
  virtual bool readRelocation(const llvm::ELF::Elf32_Rela &Rel,
                              Relocation::Type &Type, uint32_t &SymbolIndex,
                              uint32_t &Offset, int32_t &Addend) const;

  /// readRelocation - read ELF64_Rel entry
  virtual bool readRelocation(const llvm::ELF::Elf64_Rel &Rel,
                              Relocation::Type &Type, uint32_t &SymbolIndex,
                              uint64_t &Offset) const;

  /// readRel - read ELF64_Rela entry
  virtual bool readRelocation(const llvm::ELF::Elf64_Rela &Rel,
                              Relocation::Type &Type, uint32_t &SymbolIndex,
                              uint64_t &Offset, int64_t &Addend) const;

  /// symbolNeedsPLT - return whether the symbol needs a PLT entry
  bool symbolNeedsPLT(const ResolveInfo &Sym) const;

  /// symbolNeedsCopyReloc - return whether the symbol needs a copy relocation
  bool symbolNeedsCopyReloc(const Relocation &Reloc,
                            const ResolveInfo &Sym) const;

  /// symbolNeedsDynRel - return whether the symbol needs a dynamic relocation
  bool symbolNeedsDynRel(const ResolveInfo &Sym, bool SymHasPLT,
                         bool IsAbsReloc) const;

  /// isSymbolPreemtible - whether the symbol can be preemted by other
  /// link unit
  bool isSymbolPreemptible(const ResolveInfo &Sym) const;

  /// symbolHasFinalValue - return true if the symbol's value can be decided at
  /// link time
  bool symbolFinalValueIsKnown(const ResolveInfo &Sym) const;

  bool canIssueUndef(const ResolveInfo *Sym);

  virtual ResolveInfo::Desc getSymDesc(uint32_t Shndx) const {
    return ResolveInfo::Define;
  }

  /// image base
  uint64_t getImageBase(bool HasInterp, bool LoadEHdr) const;

  /// getEntry - get the entry point name
  llvm::StringRef getEntry() const;

  /// getEntrySymbol - get the entry point symbol
  const LDSymbol *getEntrySymbol() const;

  //  -----  relaxation  -----  //
  /// initBRIslandFactory - initialize the branch island factory for relaxation
  virtual bool initBRIslandFactory() { return true; }

  virtual bool initTargetStubs() { return true; }

  /// initStubFactory - initialize the stub factory for relaxation
  virtual bool initStubFactory() { return true; }

  /// getBRIslandFactory
  virtual BranchIslandFactory *getBRIslandFactory() { return IslandFactory; }

  /// getStubFactory
  virtual StubFactory *getStubFactory() { return StubFactoryInstance; }

  virtual StubFactory *getStubFactory() const { return StubFactoryInstance; }

  /// maxBranchOffset - return the max (forward) branch offset of the backend.
  /// Target can override this function if needed.
  virtual uint64_t maxBranchOffset() { return (uint64_t)-1; }

  bool isTargetReadOnly(const ELFSection &Input) const;

  /// checkAndSetHasTextRel - check section flag to set HasTextRel
  void checkAndSetHasTextRel(const ELFSection &Section);

  /// sortRelocation - sort the dynamic relocations to let dynamic linker
  /// process relocations more efficiently
  virtual void sortRelocation(ELFSection &Section);

  /// Whether the relocation belongs in the DT_REL[A]COUNT prefix, not
  /// IRELATIVE.
  virtual bool isRelativeReloc(const Relocation *R) const;

  virtual bool maySkipRelocProcessing(Relocation *Reloc) const;

  virtual int64_t getPLTAddr(ResolveInfo *Info) const;

  virtual Stub *getBranchIslandStub(Relocation *Reloc,
                                    int64_t TargetValue) const = 0;

  MemoryRegion getFileOutputRegion(llvm::FileOutputBuffer &Buffer,
                                   size_t Offset, size_t Length);

  // Set the TLS size.
  static void setTLSTemplateSize(uint64_t Sz) { TLSBaseSize = Sz; }

  static uint64_t getTLSTemplateSize() { return TLSBaseSize; }

  /// Returns the thread pointer to the executable TLS block offset.
  /// It is required for resolving local-exec / initial-exec relocations.
  std::optional<uint64_t> getTPToExecutableTLSBlockOffset() const {
    return TPToExecutableTLSBlockOffset;
  }

  /// Computes the offset for TLS variant 1 targets: TCBSize plus padding
  /// such that the offset is congruent to TLS.p_vaddr modulo TLS.p_align.
  virtual void computeTPToExecutableTLSBlockOffset();

  enum class TLSVariant { TLSVariantI, TLSVariantII, Unknown };

  virtual TLSVariant getTLSVariant() const = 0;

  /// Returns the ABI-mandated gap before the TLS block on variant 1 targets.
  virtual uint64_t getTCBSize() const = 0;

  virtual int32_t getPacketOffset(const Relocation &Reloc) const { return 0; }

  std::string getOutputRelocSectName(std::string BaseName, uint32_t Type) {
    return (Type == llvm::ELF::SHT_RELA ? ".rela" : ".rel") + BaseName;
  }

  /// LTO Flow Setup
  virtual bool ltoNeedAssembler() { return false; }

  virtual bool ltoCallExternalAssembler(const std::string &Input,
                                        std::string RelocModel,
                                        const std::string &Output) {
    return false;
  }

  virtual void AddLTOOptions(std::vector<std::string> &) {}

  virtual void fillValuesFromUser(llvm::FileOutputBuffer &Output);

  void fillRegion(MemoryRegion &Mr, const std::vector<PaddingT> &FillV) const;

  void maybeFillRegion(const OutputSectionEntry *O, MemoryRegion R) const;

  virtual bool initRelocator() = 0;

  virtual void initTargetSections(ObjectBuilder &Builder) = 0;

  virtual void initDynamicSections(InputFile &) {}

  struct DynamicSectionLayout {
    uint32_t RelType = 0;
    uint32_t RelAlign = 0;
    uint32_t GOTAlign = 0;
    uint32_t GOTPLTAlign = 0;
    uint32_t PLTAlign = 0;
  };

  /// Create this input file's dynamic relocation sections. On the first
  /// call, create the shared .got/.got.plt/.plt too.
  void initDynamicSections(InputFile &InputFile,
                           const DynamicSectionLayout &Layout);

  virtual void initTargetSymbols() = 0;

  /// getRelEntrySize - the size in BYTE of rel type relocation
  virtual size_t getRelEntrySize() = 0;

  /// getRelEntrySize - the size in BYTE of rela type relocation
  virtual size_t getRelaEntrySize() = 0;

  virtual Relocation::Type getCopyRelType() const;

  uint64_t getSymbolSize(LDSymbol *Symbol) const;

  uint64_t getSymbolInfo(LDSymbol *Symbol) const;

  uint8_t getSymbolBinding(LDSymbol *Symbol) const;

  uint64_t getSymbolValue(LDSymbol *Symbol) const;

  std::pair<uint16_t, uint32_t> getSymbolShndx(LDSymbol *Symbol) const;

  /// emitSymbol32 - emit an ELF32 symbol
  void emitSymbol32(llvm::ELF::Elf32_Sym &Sym32, LDSymbol *Symbol, char *Strtab,
                    size_t StringTableSize, size_t SymtabIdx, bool IsDynSymTab);

  /// emitSymbol64 - emit an ELF64 symbol
  void emitSymbol64(llvm::ELF::Elf64_Sym &Sym64, LDSymbol *Symbol, char *Strtab,
                    size_t StringTableSize, size_t SymtabIdx, bool IsDynSymTab);

  /// createProgramHdrs - base on output sections to create the program headers
  bool createProgramHdrs();

  /// createScriptProgramHdrs - Create program headers mentioned in Linker
  /// Script
  bool createScriptProgramHdrs();

  void warnRWXSegments();

  bool assignOffsets(uint64_t Offset);

  void evaluateAssignments(OutputSectionEntry *Output);

  void evaluatePostOutputSectionAssignments(OutputSectionEntry *Output);

  // Print padding between end and start fragments of adjacent rules
  std::vector<PaddingT>
  getPaddingBetweenFragments(ELFSection *Section, const Fragment *StartFrag,
                             const Fragment *EndFrag) const;

  /// createScriptProgramHdrs - Create program headers mentioned in Linker
  /// Script
  bool createSegmentsFromLinkerScript();

  virtual void initSegmentFromLinkerScript(ELFSegment *Segment) {}

  /// setupOutputAddresses - assign sections addresses/offsets when using pre-
  /// defiend program headers from LinkerScript
  void setupOutputAddresses();

  /// doCreateProgramHdrs - backend can implement this function to create the
  /// target-dependent segments
  virtual void doCreateProgramHdrs() {}

  /// Evaluate target symbols before relaxation.
  virtual void evaluateTargetSymbolsBeforeRelaxation() {}

  /// setupProgramHdrs - set up the attributes of segments
  ///  (i.e., offset, addresses, file/mem size, flag,  and alignment)
  bool setupProgramHdrs();

  /// getSegmentFlag - give a section flag and return the corresponding segment
  /// flag
  inline uint32_t getSegmentFlag(const uint32_t SectionFlag);

  virtual bool finalizeScanRelocations() { return true; }

  /// setOutputSectionOffset - helper function to set output sections' offset.
  bool setOutputSectionOffset();

  /// placeOutputSections - place output sections based on SectionMap
  bool placeOutputSections();

  /// layout - layout method
  bool layout();

  /// preLayout - Backend can do any needed modification before layout
  void preLayout();

  /// postLayout -Backend can do any needed modification after layout
  bool postLayout();

  void printCref(bool LTOPhase) const;

  /// printLayout
  bool printLayout();

  /// preLayout - Backend can do any needed modification before layout
  virtual void doPreLayout() {}

  /// postLayout -Backend can do any needed modification after layout
  virtual void doPostLayout();

  /// postProcessing - Backend can do any needed modification in the final stage
  virtual eld::Expected<void> postProcessing(llvm::FileOutputBuffer &Output);

  /// copy plugin provided replacement content (registered via
  /// LinkerWrapper::replaceSymbolContent) into the output
  /// buffer. This must run before relocations are synced so that relocations
  /// targeting the replaced symbol are applied on top of the new content rather
  /// than being clobbered by it.
  void applyPluginFragmentReplacements(llvm::FileOutputBuffer &Output);

  /// dynamic - the dynamic section of the target machine.
  virtual ELFDynamic *getDynamicTable() { return DynamicTable; }

  /// reserveTargetDynamicEntries - reserve target-specific .dynamic entries.
  virtual void reserveTargetDynamicEntries() {}

  /// applyTargetDynamicEntries - apply target-specific .dynamic entries.
  virtual void applyTargetDynamicEntries() {}

  /// relax - the relaxation pass
  virtual bool relax();

  /// preRelaxation - Backend can override this function to do any setup
  /// required before relaxation passes.
  virtual void preRelaxation() {}

  /// mayBeRelax - Backend can orevride this function to add its relaxation
  /// implementation. Set finished to true if no more passes are needed.
  virtual void mayBeRelax(int Pass, bool &Finished) { Finished = true; }

  /// postRelax - Called once after relax()'s fixed-point loop finishes, and
  /// then repeatedly while finished is false, with createProgramHdrs() run
  /// by the caller between calls. Backends that defer relaxation edits can
  /// override this to commit them.
  virtual void postRelax(bool &Finished) { Finished = true; }

  virtual void setOptions() {}

  void assignOffsetsToSkippedSections();

  virtual bool checkForLinkerScriptPhdrErrors() const;

  virtual void initializeAttributes() {}

  virtual std::optional<uint64_t>
  lookupTombstoneOverride(const Relocation *R) const;

  /// True if the symbol of the relocation is in a section that is not in the
  /// output, so that a tombstone is written in place of its address.
  bool isTargetDiscarded(const Relocation &R) const;

  virtual uint64_t getTombstoneValue(const Relocation *R) const;

  virtual uint64_t getDefaultTombstoneValue(const Relocation *R) const;

  virtual bool hasSymInfo(const Relocation *X) const { return true; }

  virtual DynRelocType getDynRelocType(const Relocation *X) const {
    return DEFAULT;
  }
  LDSymbol &defineSymbolforCopyReloc(eld::IRBuilder &Builder, ResolveInfo *Sym,
                                     ResolveInfo *OrigSym);

  // Find segment with a name segmentName.
  ELFSegment *findSegment(std::string SegmentName) const {
    auto seg = ScriptSegmentsByName.find(SegmentName);
    if (seg == ScriptSegmentsByName.end())
      return nullptr;
    return seg->getValue();
  }

  std::unordered_map<const ResolveInfo *, VersionSymbol *> &getSymbolScopes() {
    return SymbolScopes;
  }

  const std::unordered_map<const ResolveInfo *, VersionSymbol *> &
  getSymbolScopes() const {
    return SymbolScopes;
  }

  void addSymbolScope(ResolveInfo *R, VersionSymbol *V) { SymbolScopes[R] = V; }

  VersionSymbol *getSymbolScope(const ResolveInfo *R) const {
    auto It = SymbolScopes.find(R);
    if (It != SymbolScopes.end())
      return It->second;
    return nullptr;
  }

  std::vector<Relocation *> &getInternalRelocs() { return InternalRelocs; }

  // If the backend needs to take care of clearing any data structures or
  // inspecting them, this is the last chance before merging.
  virtual void finishAssignOutputSections() { return; }

  // Return if the Targets have updated some section properties, due to which
  // the linker needs to REDO assigning addresses.
  virtual bool updateTargetSections() { return false; }

  // The target can decide on how we want to handle BSS sections.
  virtual bool handleBSS(const ELFSection *Prev, const ELFSection *Cur) const {
    return (Prev->isNoBits() && !Cur->isNoBits());
  }

  bool RunPluginsAndProcessHelper(SectionMap::OutputSectionEntryDescList &M,
                                  bool MatchSections = false);

  bool InitializePlugins(SectionMap::OutputSectionEntryDescList &O);

  bool CleanupPlugins(SectionMap::OutputSectionEntryDescList &O);

  bool RunVAPluginsAndProcess(SectionMap::OutputSectionEntryDescList &O);

  void pluginLinkSections(OutputSectionEntry *A, OutputSectionEntry *B);

  // -----------------Support for Provide-----------------------------
  void addProvideSymbol(llvm::StringRef SymName, Assignment *ProvideCmd) {
    ASSERT(!ProvideMap.count(SymName),
           "Provide symbol of the same name already exists!");
    ProvideMap[SymName] = ProvideCmd;
  }

  bool isSymInProvideMap(llvm::StringRef SymName) {
    return ProvideMap.count(SymName);
  }

  void addSymDefProvideSymbol(llvm::StringRef SymName,
                              ResolveInfo::Type ResolverType, uint64_t SymVal,
                              InputFile *File) {
    if (!SymDefProvideMap.count(SymName))
      SymDefProvideMap[SymName] = std::make_tuple(ResolverType, SymVal, File);
  }

  LDSymbol *canProvideSymbol(ResolveInfo *R);

  LDSymbol *canProvideSymbol(llvm::StringRef Name);
  // ----------------Linker emitted comment section ---------------------
  virtual void makeVersionString();

  // ------------------- GOT/PLT sections -------------------------------
  ELFSection *getGOT() const;
  ELFSection *getGOTPLT() const;
  ELFSection *getPLT() const;
  ELFSection *getRelaDyn() const;
  ELFSection *getRelaPLT() const;

  // Report error if GOT/PLT/GOTPLT sections are discarded.
  // They are used to report the error when the section is required but is
  // discarded.
  void reportErrorIfGOTIsDiscarded(ResolveInfo *R) const;
  void reportErrorIfPLTIsDiscarded(ResolveInfo *R) const;
  void reportErrorIfGOTPLTIsDiscarded(ResolveInfo *R) const;

  void traceGOTCreation(GOT::GOTType T, const ResolveInfo *R) const;

  void tracePLTCreation(const ResolveInfo *R) const;

  virtual LDSymbol *getGOTSymbol() const { return GOTSymbol; }

  void recordRelativeReloc(Relocation *R, const Relocation *N) {
    RelativeRelocMap[N] = R;
  }

  // -----------------Segment Size Helper --------------------------------
  bool isOffsetAssigned() const { return OffsetsAssigned; }

  bool setupSegment(ELFSegment *E);

  // Setup the segment Offset with 'S' as the section previous to the section
  // and BeginOffset the start Offset of the segment.
  std::pair<int64_t, ELFSection *> setupSegmentOffset(ELFSegment *E,
                                                      ELFSection *S = nullptr,
                                                      int64_t BeginOffset = 0);

  // ----------------------PHDR/FILEHDR support----------------------------

  void clearSegmentOffset(ELFSegment *S);

  virtual bool validateArchOpts() const { return true; }

  /// Handle a target-specific relocation. Return true if a relocation was
  /// handled here, false otherwise.
  virtual bool handleRelocation(ELFSection *Section, Relocation::Type Type,
                                LDSymbol &Sym, uint32_t Offset,
                                Relocation::Address Addend) {
    return false;
  }

  virtual bool handlePendingRelocations(ELFSection *S) { return true; }

  virtual bool shouldIgnoreRelocSync(Relocation *Reloc) const { return false; }

  // Sometimes an internal value is stored in Relocation::Type (RISC-V
  // Vendor/Internal relocations), This maps the internal relocation type back
  // to the external relocation type it came from, for emit-relocs.
  virtual Relocation::Type
  getRemappedInternalRelocationType(Relocation::Type T) const {
    return T;
  }

  // ------------------- EhFrame Hdr -------------------------------
  EhFrameHdrSection *getEhFrameHdr() const { return EhFrameHeaderSection; }

  void createEhFrameFillerAndHdrFragment();

  // ------------------- SFrame support -------------------------------
  ELFSection *getSFrameSection() const { return SFrameOutputSection; }

  void createSFrameFragment();

  // ------------------------- EhFrame Hdr support ----------------
  bool hasEhFrameHdr() const { return EhFrameHeaderFragment != nullptr; }

  void populateEhFrameHdrWithNoFDEInfo() { EhFrameHdrContainsTable = false; }

  // Relocator support for accessing Section Information from Linker script
  // symbol.
  ELFSection *getSectionInfo(LDSymbol *Symbol) const;

  // ------------------------- Get Segments for Section ----------------
  const std::vector<ELFSegment *>
  getSegmentsForSection(const OutputSectionEntry *O) const;

  // -----------------Decide to emit symbol in the Output -------------------
  virtual bool addSymbolToOutput(ResolveInfo *Info) { return true; }

  // --------------------Input file special processing -------------------
  virtual bool processInputFiles(std::vector<InputFile *> &Inputs) {
    return true;
  }

  // ----------------provide standard symbol support ----------------
  bool isStandardSymbol(llvm::StringRef Symbol) const;

  void setStandardSymbol(llvm::StringRef Symbol, ResolveInfo *R);

  ResolveInfo *getStandardSymbol(llvm::StringRef Symbol);

  // ---------------- magic symbol support ----------------
  // Test if the SymbolName refers to a magic section symbol. If yes, return the
  // section name. Otherwise, return an empty string.
  static llvm::StringRef parseSectionMagicSymbol(llvm::StringRef SymbolName);

  static bool isSectionMagicSymbol(llvm::StringRef Name);

  // Scan global symbols after layout and define section magic symbols.
  bool defineStandardAndSectionMagicSymbols();

  // -----------------------Backend symbols support ----------------
  virtual bool addSymbols() { return true; }

  // -------------------- Finalize Layout callback ----------------
  virtual bool finalizeLayout() { return true; }

  struct SectionAddrs {
    uint64_t Vma = 0;
    uint64_t Lma = 0;
  };

  struct LayoutSnapshot {
    llvm::DenseMap<const OutputSectionEntry *, SectionAddrs> OutSections;
    std::vector<uint64_t> AssignmentValues;
  };

  struct DivergenceResult {
    const OutputSectionEntry *OutputSection = nullptr;
    const Assignment *Assignment = nullptr;
  };

  bool convergeLayout();

  LayoutSnapshot captureLayoutSnapshot() const;

  void captureAssignmentsSnapshot(LayoutSnapshot &S) const;

  DivergenceResult findDivergence(const LayoutSnapshot &Prev,
                                  const LayoutSnapshot &Cur) const;

  const Assignment *findAssignmentDivergence(const LayoutSnapshot &Prev,
                                             const LayoutSnapshot &Cur) const;

  // --- Exclude symbol support
  void markSymbolForRemoval(const ResolveInfo *S);

  // --- Support Relaxed Relocations --------------
  virtual bool isRelocationRelaxed(Relocation *R) const { return false; }

  // --- Get the symbol address for GOT -------------
  virtual size_t getGOTSymbolAddr() const;

  /// Returns true if file header is loaded.
  bool isFileHeaderLoaded() const {
    if (!getEhdr() || !isEhdrInLayout())
      return false;
    return isOutputSectionInLoadSegment(getEhdr()->getOutputSection());
  }

  /// Returns true if PHDRS is loaded.
  bool isPHDRSLoaded() const {
    if (!getPhdr() || !isPhdrInLayout())
      return false;
    return isOutputSectionInLoadSegment(getPhdr()->getOutputSection());
  }

  bool isOutputSectionInLoadSegment(OutputSectionEntry *OSE) const;

  const ELFSegment *
  getLoadSegmentForOutputSection(OutputSectionEntry *OSE) const;

  ELFSection *getEhdr() const { return ELFHeaderSection; }

  ELFSection *getPhdr() const { return ProgramHeaderSection; }

  uint64_t getSizeOfHeaders() const;

  /// Returns the common symbol associated with the section 'commonSection'.
  LDSymbol *getCommonSymbol(const CommonELFSection *CommonSection) const;

  /// Returns the image start virtual memory address.
  uint64_t getImageStartVMA() const;

  bool hasImageStartVMA() const { return InitialImageVMA.has_value(); }

  // Allow backends to override sections that are processed for garbage
  // collection
  virtual std::optional<bool>
  shouldProcessSectionForGC(const ELFSection &S) const {
    return std::nullopt;
  }

  // -------------------------------MEMORY Support ------------------------
  eld::Expected<bool> createMemoryRegions();

  eld::Expected<bool> addScriptMemoryRegion(MemoryDesc &MemDesc);

  /// Returns number of symbols in the PLT.
  virtual std::size_t PLTEntriesCount() const = 0;

  /// Returns number of symbols in the GOT.
  virtual std::size_t GOTEntriesCount() const = 0;

  /// Returns number of NOLOAD sections.
  std::size_t NOLOADSectionsCount() const { return NoLoadSections.size(); }

  // ----------------------- Provide Symbols Support --------------------
  void provideSymbols();

  virtual void setDefaultConfigs();

  // ----------------------- BuildID Support --------------------
  eld::Expected<void> finalizeAndEmitBuildID(llvm::FileOutputBuffer &Output);

  void setNeedEhdr() { NeedEhdr = true; }

  void setNeedPhdr() { NeedPhdr = true; }

  bool isEhdrNeeded() const { return NeedEhdr; }

  bool isPhdrNeeded() const { return NeedPhdr; }

  // ----------------------- Patching -----------------------------------
  // Symbol versioning helpers
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  void initSymbolVersioningSections();
  ELFSection *getGNUVerSymSection() const { return GNUVerSymSection; }
  ELFSection *getGNUVerDefSection() const { return GNUVerDefSection; }
  GNUVerDefFragment *getGNUVerDefFragment() const { return GNUVerDefFrag; }
  ELFSection *getGNUVerNeedSection() const { return GNUVerNeedSection; }
  GNUVerNeedFragment *getGNUVerNeedFragment() const { return GNUVerNeedFrag; }
  void setShouldEmitVersioningSections(bool Should) {
    ShouldEmitVersioningSections = Should;
  }
  bool shouldEmitVersioningSections() const {
    return ShouldEmitVersioningSections;
  }
  std::optional<uint16_t> getSymbolVersionID(const ResolveInfo *R) const {
    auto It = OutputVersionIDs.find(R);
    if (It == OutputVersionIDs.end())
      return std::nullopt;
    return It->second;
  }
#endif

  const Assignment *getLatestAssignment(llvm::StringRef SymName) {
    auto It = SymbolNameToLatestAssignment.find(SymName);
    if (It != SymbolNameToLatestAssignment.end())
      return It->getValue();
    return nullptr;
  }

  void updateLatestAssignment(llvm::StringRef SymName, const Assignment *A) {
    SymbolNameToLatestAssignment[SymName] = A;
  }

protected:
  virtual int getNumReservedSegments() const { return ReservedSegmentCount; }

  void DefineStandardSymFromSegment(llvm::StringRef Start, llvm::StringRef SymB,
                                    uint32_t IncludePermissions,
                                    uint32_t ExcludePermissions,
                                    int SymBAlign = 0, bool IsBSS = false,
                                    bool SearchBackwards = false,
                                    uint32_t SegType = llvm::ELF::PT_LOAD);

  void setStartOffset(int64_t Off) { StartOffset = Off; }

  // ------------------ Target Specific segment support ------------
  virtual void addTargetSpecificSegments();

  void addSectionInfo(LDSymbol *Symbol, ELFSection *Section);

  /// Returns the name of the common symbol associated with the section
  /// 'commonSection'.
  std::string getCommonSymbolName(const CommonELFSection *CommonSection) const;

private:
  uint32_t getOneEhdrSize() const;

  uint32_t getOnePhdrSize() const;

  // Utility function to determine which assignments can be skipped.
  bool shouldskipAssert(const Assignment *Assign) const;

  bool checkBssMixing(const ELFSegment &Seg) const;

  bool checkCrossReferences();

  void checkCrossReferencesHelper(InputFile *Input);

  bool canSkipSymbolFromExport(ResolveInfo *R, bool IsEntry = false) const;

  inline static uint64_t TLSBaseSize = 0;

  std::optional<uint64_t> TPToExecutableTLSBlockOffset;

  std::optional<uint64_t> getLowestTLSSegmentVirtualAddr() const;

  std::optional<uint64_t> getMaxTLSSegmentAlign() const;

  void changeSymbolsFromAbsoluteToGlobal(OutputSectionEntry *Out);

  // Evaluate defsym assignments and script assignments that appear outside
  // sections.
  void evaluateBeforeSectionsAssignments(bool EvaluateAsserts = true);

  bool isRelROSection(const ELFSection *Sect) const;

  bool applyVersionScriptScopes();

  bool isGOTAndGOTPLTMerged() const;

  void ConvertWeakUndefs();

  // --------------------- PHDRS/FILEHDR support -----------------

  // This function appends contents of FILE header / PHDR's into the
  // output section layout.
  bool addPhdrsIfNeeded();

  void createFileHeader();

  void createProgramHeader();

  void addFileHeaderToLayout();

  void addProgramHeaderToLayout();

  std::optional<std::pair<uint64_t, uint64_t>>
  getFirstLoadSegmentAddresses() const;

  void setHeaderAddresses(uint64_t VAddr, uint64_t PAddr);

  // ----------------------Handle Assert --------------------------
  void evaluateAsserts();

  // ----------------------- Unique output section support --------------------
  ELFSection *getOutputRelocationSection(ELFSection *S, ELFSection *Rs);

  // ----------------------- MEMORY Support --------------------
  void clearMemoryRegions();

  void verifyMemoryRegions();

  eld::Expected<void> printMemoryRegionsUsage();

  bool assignMemoryRegions();

  // ---------------------------Section Overlap----------------------------
  void checkOverlap(llvm::StringRef Name, std::vector<SectionOffset> &Sections,
                    bool IsVirtualAddr);

  std::string rangeToString(uint64_t Addr, uint64_t Len);

  /// Returns all the symbols on which the PROVIDE symbol 'symName' depends upon
  /// but which are not referenced anywhere in the user program.
  /// Indirectly reference here implies that the user-program indirectly depends
  /// upon these symbols.
  void findIndirectlyReferencedProvideSyms(
      llvm::StringRef SymName,
      std::unordered_set<std::string> &IndirectReferenceProvideSyms);

  /// Returns true if the provide symbol provided by the provideCmd is actually
  /// being used for the link.
  bool isProvideSymBeingUsed(const Assignment *ProvideCmd) const;

  // --------------------------Provide target specific symbol values -------
  void resolveTargetDefinedSymbols();

  bool verifySegments() const;

private:
  // Reserved segments.
  int32_t ReservedSegmentCount = 0;

  bool NewSectionsAddedToLayout = false;

  // By default we set file header and program header to not show up in the
  // image layout
  bool EhdrInLayout = false;

  bool PhdrInLayout = false;

  // Define standard and section magic symbols, if the relocation refers to one.
  void defineStandardAndSectionMagicSymbol(const ResolveInfo &ResolveInfo);

  // This is used as a communication mechanism between when a new section is
  // added to the image layout, causing image layout to resume from start
  // of the image
  bool isNewSectionsAddedToLayout() const;

  // This function is called when an orphan section is encountered.
  // It returns true if the orphan handling flag is set to "error"
  // and false otherwise. This function also emits appropriate diagnostics
  // in case the flag is set to "warn" or "error".
  bool handleOrphanSection(const ELFSection *Elem) const;

  bool isSymbolStringTableSection(const ELFSection *Elem) const;

  bool isNonDymSymbolStringTableSection(const ELFSection *Elem) const;

  // This is used as a communication mechanism between when a new section is
  // added to the image layout, causing image layout to resume from start
  // of the image. This cause the state to be reset.
  void resetNewSectionsAddedToLayout();

  // This is used as a communication mechanism between when a new section is
  // added to the image layout, causing image layout to resume from start
  // of the image. This cause the image layout to be recomputed
  void setNewSectionsAddToLayout();

  // This function sets that the image layout contains file header
  void setEhdrInLayout() { EhdrInLayout = true; }

  // This function sets that the image layout contains program header
  void setPhdrInLayout() { PhdrInLayout = true; }

  // This function returns if the file header is present in
  // the output image layout
  bool isEhdrInLayout() const { return EhdrInLayout; }

  bool isPhdrInLayout() const { return PhdrInLayout; }

  // This function is the core function to set the file header and the program
  // header when loaded assign a proper virtual address
  bool allocateHeaders();

  // Setup TLS alignment and check for any layout issues
  bool setupTLS();

  /// Assigns the version IDs to the dynamic symbols.
#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  void assignOutputVersionIDs();

  /// Validates versioned dynamic symbols and adds missing version nodes for
  /// executable-defined exports. Reports undefined versioned symbols and
  /// missing version nodes for shared-library output.
  bool validateVersionedSymbolsAndAddImplicitNodes();

  void setSymbolVersionID(const ResolveInfo *R, uint16_t VerID) {
    OutputVersionIDs[R] = VerID;
  }

public:
  // Records non-canonical versioned symbols. It is primarily used to
  // suppress emitting of non-canonical symbols in the output symbol tables.
  void addNonCanonicalVersionedSym(const ResolveInfo *R) {
    NonCanonicalVersionedSyms.insert(R);
  }

  bool isNonCanonicalVersionedSym(const ResolveInfo *R) const {
    return NonCanonicalVersionedSyms.count(R) != 0;
  }

  // Reconstruct the .symtab strtab string for a ResolveInfo:
  //   - shared-library origin: single `@` (canonical name unchanged).
  //   - object origin, default-version flag set: "base@@version".
  //   - object origin, non-default:               "base@version".
  //   - non-versioned:                            R.name() unchanged.
  std::string getSymbolTableName(const ResolveInfo &R) const;

private:
#endif

protected:
  LinkerConfig &LinkConfig;
  Module &LinkModule;

  // Standard output sections (.shstrtab, .symtab, .strtab, .symtab_shndxr)
  ELFSection *SectionNameTable = nullptr;
  ELFSection *StringTableSection = nullptr;
  ELFSection *SymbolTableSection = nullptr;
  ELFSection *SymbolTableIndexSection = nullptr;

  // TargetInfo
  TargetInfo *TargetDetails = nullptr;

  // ELF segment factory
  ELFSegmentFactory *ProgramSegments = nullptr;

  // branch island factory
  BranchIslandFactory *IslandFactory = nullptr;

  // stub factory
  StubFactory *StubFactoryInstance = nullptr;

  // map the LDSymbol to its index in the output static symbol table
  llvm::DenseMap<LDSymbol *, uint32_t> SymIndexMap;

  // map the LDSymbol to its index in the output dynamic symbol table
  llvm::DenseMap<LDSymbol *, uint32_t> DynSymIndexMap;

  // output section map
  std::unordered_map<ELFSection *, ELFSection *> OutputSectionMap;

  // section .eh_frame_hdr
  EhFrameHdrSection *EhFrameHeaderSection = nullptr;

  // EhFrameHdr fragment
  Fragment *EhFrameHeaderFragment = nullptr;

  // eh_frame filler section
  ELFSection *EhFrameFillerSection = nullptr;

  // section .sframe
  ELFSection *SFrameOutputSection = nullptr;

  // SFrame fragment
  Fragment *SFrameDataFragment = nullptr;

  // ----- dynamic flags ----- //
  // DF_TEXTREL of DT_FLAGS
  bool HasTextRel = false;

  // DF_STATIC_TLS of DT_FLAGS
  bool HasStaticTLS = false;

  // Has Offsets been assigned already for all segments ?
  bool OffsetsAssigned = false;

  // Does EhFrameHdr need to populate FDE information ?
  bool EhFrameHdrContainsTable = true;

  // Elf header.
  ELFSection *ELFHeaderSection = nullptr;

  // Program header.
  ELFSection *ProgramHeaderSection = nullptr;

  // SysV Hash
  ELFSection *SysVHash = nullptr;

  // GNU Hash
  ELFSection *GNUHash = nullptr;

  // Comment section.
  ELFSection *CommentSection = nullptr;

  // .note.qc.timing
  ELFSection *OutputTimingSection = nullptr;
  TimingFragment *OutputTimingFragment = nullptr;

  // NONE segment
  ELFSegment *NoneSegment = nullptr;

  // Build ID Section
  ELFSection *BuildIDSection = nullptr;
  BuildIDFragment *BuildIDNote = nullptr;

  // Dynamic string table
  ELFSection *DynamicStringSection = nullptr;
  DynStrFragment *DynamicStrings = nullptr;

  // Dynamic symbol table
  ELFSection *DynamicSymbolSection = nullptr;
  DynSymFragment *DynamicSymbolFragment = nullptr;

  // Dynamic section
  ELFSection *DynamicSection = nullptr;
  DynamicFragment *DynamicSectionFragment = nullptr;
  ELFDynamic *DynamicTable = nullptr;

  // Start Offset.
  int64_t StartOffset = 0;

  std::vector<ResolveInfo *> DynamicSymbols;

  bool IsSectionTracingRequested = false;

  std::unordered_map<LDSymbol *, ELFSection *> SymbolToSection;

  llvm::StringMap<ELFSegment *> ScriptSegmentsByName;
  std::unordered_map<const OutputSectionEntry *, std::vector<ELFSegment *>>
      SegmentsByOutputSection;
  // Section to a NOTE segment map.
  std::unordered_map<const OutputSectionEntry *, ELFSegment *>
      NoteSegmentsByOutputSection;
  llvm::DenseMap<ELFSection *, std::vector<PaddingT>> PaddingMap;
  // Version script wildcard match will populate this scope
  std::unordered_map<const ResolveInfo *, VersionSymbol *> SymbolScopes;
  std::vector<ELFSection *> NoLoadSections;
  // All provide symbols that may need to be defined.
  llvm::StringMap<Assignment *> ProvideMap;

  // All sym def provide symbols that may need to be defined.
  llvm::StringMap<SymDefInfo> SymDefProvideMap;
  std::vector<Relocation *> InternalRelocs;
  std::unordered_map<OutputSectionEntry *, std::vector<Fragment *>>
      OutputSectionToFrags;
  llvm::StringMap<ResolveInfo *> ProvideStandardSymbols;
  // Unique output section support
  std::unordered_map<ELFSection *, ELFSection *>
      RelocationSectionForOutputSection;
  // Exclude symbol support
  std::unordered_set<const ResolveInfo *> SymbolsToRemove;

  // Memory Region support
  std::unordered_map<std::string, ScriptMemoryRegion *> MemoryRegionMap;

  // Dynamic linking
  ELFSection *GOTSection = nullptr;
  ELFSection *GOTPLTSection = nullptr;
  ELFSection *PLTSection = nullptr;
  ELFSection *RelDynSection = nullptr;
  ELFSection *RelPLTSection = nullptr;
  LDSymbol *GOTSymbol = nullptr;
  llvm::DenseMap<const Relocation *, Relocation *> RelativeRelocMap;

  // __rel[a]_iplt_start / __rel[a]_iplt_end range symbols for static IFunc
  // (R_*_IRELATIVE) support.
  LDSymbol *IRelativeStart = nullptr;
  LDSymbol *IRelativeEnd = nullptr;

  std::optional<uint64_t> InitialImageVMA;

  llvm::DenseSet<OutputSectionEntry *> PluginLinkedSections;

  // Load file header and program header ?
  bool NeedEhdr = false;

  bool NeedPhdr = false;

#ifdef ELD_ENABLE_SYMBOL_VERSIONING
  bool ShouldEmitVersioningSections = false;
  ELFSection *GNUVerSymSection = nullptr;
  ELFSection *GNUVerDefSection = nullptr;
  GNUVerDefFragment *GNUVerDefFrag = nullptr;
  ELFSection *GNUVerNeedSection = nullptr;
  GNUVerNeedFragment *GNUVerNeedFrag = nullptr;
  std::unordered_map<const ResolveInfo *, uint16_t> OutputVersionIDs;
  std::unordered_set<const ResolveInfo *> NonCanonicalVersionedSyms;
#endif

  llvm::StringMap<const Assignment *> SymbolNameToLatestAssignment;
};

} // namespace eld

#endif
