//===- GeneralOptions.h----------------------------------------------------===//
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
#ifndef ELD_CONFIG_GENERALOPTIONS_H
#define ELD_CONFIG_GENERALOPTIONS_H
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/PluginAPI/Expected.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/WildcardPattern.h"
#include "eld/Support/FileSystem.h"
#include "eld/Support/Memory.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/Compression.h"
#include "llvm/Support/GlobPattern.h"
#include "llvm/Support/Regex.h"
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace eld {
class ELFSection;
class Input;
class ZOption;
/** \class GeneralOptions
 *  \brief GeneralOptions collects the options that not be one of the
 *     - input files
 *     - attribute of input files
 */
class GeneralOptions {
public:
  typedef llvm::StringMap<std::string> SymbolRenameMap;

  typedef llvm::StringMap<uint64_t> AddressMapType;

  enum class SeparateSegmentKind { None, Code, Loadable };

  enum StripSymbolMode {
    KeepAllSymbols,
    StripTemporaries,
    StripLocals,
    StripAllSymbols
  };

  enum OrphanMode { Place, Warn, Error, Invalid };

  enum class ICFMode { None, Safe, All };

  enum ErrorStyleType { gnu, llvm };

  enum HashStyle { SystemV = 0x1, GNU = 0x2, Both = 0x3 };

  enum class RISCVRelaxTbljalMode { None, Zcmt, Xqccmt };

  enum TraceType { T_Files = 0x1, T_Trampolines = 0x2, T_Symbols = 0x4 };

  enum LTOOptionType {
    LTONone = 0x0,
    LTOVerbose = 0x1,
    LTOPreserve = 0x2,
    LTOCodeGen = 0x4,
    LTOAsmOpts = 0x10,
    LTOAsmFileOpt = 0x20,
    LTOOutputFileOpt = 0x40,
    LTODisableLinkOrder = 0x80,
    LTOCacheEnabled = 0x200
  };

  enum SortCommonSymbols { AscendingAlignment, DescendingAlignment };

  enum SortSection { Name, Alignment };

  typedef std::vector<std::string> RpathListType;

  typedef std::vector<std::string> ScriptListType;

  typedef std::vector<StrToken *> UndefSymListType;

  typedef std::set<std::string> ExcludeLIBSType;

  typedef ExcludeLIBSType DynListType;

  typedef ExcludeLIBSType ExtList;

  struct RemapEntry {
    std::string Pattern;
    std::string Replacement;
  };
  typedef std::vector<RemapEntry> RemapInputsType;

  using DeadRelocInNonAllocType =
      std::vector<std::pair<llvm::GlobPattern, uint64_t>>;

  typedef std::unordered_map<const ResolveInfo *,
                             std::vector<std::pair<const InputFile *, bool>>>
      CrefTableType;

  typedef std::vector<std::string> PreserveList;
  using RpathRange = llvm::iterator_range<RpathListType::iterator>;
  using UndefSymRange = llvm::iterator_range<UndefSymListType::iterator>;
  using DynListRange = llvm::iterator_range<DynListType::iterator>;
  using ExtListRange = llvm::iterator_range<ExtList::iterator>;
  using StringListConstRange =
      llvm::iterator_range<std::vector<std::string>::const_iterator>;

public:
  GeneralOptions(DiagnosticEngine *);
  ~GeneralOptions();

  GeneralOptions() = delete;
  GeneralOptions(const GeneralOptions&) = delete;
  GeneralOptions(GeneralOptions&&) = delete;

  /// stats
  void setStats(llvm::StringRef Stats);

  /// trace
  eld::Expected<void> setTrace(const char *TraceSpec);

  bool setRequestedTimingRegions(const char *TimingRegion);

  void setTrace(bool EnableTrace);

  bool traceSymbol(const std::string &SymbolName) const;

  bool traceSymbol(const LDSymbol &Sym, const ResolveInfo &RI) const;

  bool traceSymbol(const ResolveInfo &RI) const;

  bool traceSection(const std::string &SectionName) const;

  bool traceSection(const Section *S) const;

  bool traceReloc(std::string const &RelocName) const;

  bool tracePlugin(std::string const &PluginName) const;

  bool traceLTO(void) const;

  bool codegenOpts(void) const;

  bool asmopts(void) const;

  uint32_t getTrace() const { return DiagEngine->getPrinter()->getTrace(); }

  void setBsymbolic(bool Enabled = true) { Symbolic = Enabled; }

  bool getBsymbolic() const { return Symbolic; }

  void setBsymbolicFunctions(bool Enabled = true) {
    SymbolicFunctions = Enabled;
  }

  bool getBsymbolicFunctions() const { return SymbolicFunctions; }

  void setPIE(bool Enabled = true) { PIE = Enabled; }

  bool isPIE() const { return PIE; }

  void setBgroup(bool Enabled = true) { Group = Enabled; }

  bool getBgroup() const { return Group; }

  void setLinkerPath(const std::string &Path) { LinkerPath = Path; }

  const std::string &getLinkerPath() const { return LinkerPath; }

  void setDyld(const std::string &Interpreter) {
    Dyld = Interpreter;
    HasDyld = true;
  }

  std::string getSOName() const { return SoName; }

  void setSOName(std::string Path) {
    size_t Pos = Path.find_last_of(sys::fs::separator);
    if (std::string::npos == Pos)
      SoName = Path;
    else
      SoName = Path.substr(Pos + 1);
  }

  const std::string &getDyld() const { return Dyld; }

  void setDtInit(const std::string &SymbolName) { DtInit = SymbolName; }

  const std::string &getDtInit() const { return DtInit; }

  void setDtFini(const std::string &SymbolName) { DtFini = SymbolName; }

  const std::string &getDtFini() const { return DtFini; }

  bool hasDyld() const { return HasDyld; }

  void setOutputFileName(const std::string &FileName);

  std::string outputFileName() const {
    if (OutputFileName.has_value())
      return *OutputFileName;
    return "a.out";
  }

  bool hasOutputFileName() const { return OutputFileName.has_value(); }

  void setEmitOutputFile(bool Enable = true) { EmitOutputFile = Enable; }

  bool shouldEmitOutputFile() const { return EmitOutputFile; }

  void setVerbose(int8_t Verbose = 1);

  void setColor(bool Enabled = true) { ColorEnabled = Enabled; }

  bool getColor() const { return ColorEnabled; }

  void setNoUndefined(bool Enabled = true) {
    NoUndefined = (Enabled ? YES : NO);
  }

  void setNoInhibitExec(bool Enabled);

  bool getNoInhibitExec() const { return NoInhibitExec; }

  bool getNoGnuStack() const { return NoGnuStack; }

  void setNoTrampolines() { NoTrampolines = true; }

  bool getNoTrampolines() const { return NoTrampolines; }

  void setMulDefs(bool Enabled = true) { MulDefs = (Enabled ? YES : NO); }

  void setWarnOnce(bool Enabled = true) { WarnOnce = Enabled; }

  bool getWarnOnce() const { return WarnOnce; }

  void setEhFrameHdr(bool Enabled = true) {
    CreateEhFrameHdr = Enabled;
    CreateEhFrameHdrSet = true;
  }

  ///  -----  the -z options  -----  ///
  /// \p Option must not have kind ZOption::Unknown; callers are expected to
  /// filter unrecognized -z options themselves.
  eld::Expected<void> addZOption(const eld::ZOption &Option);

  bool hasCombReloc() const { return CombReloc; }

  bool hasNoUndefined() const { return (Unknown != NoUndefined); }

  bool isNoUndefined() const { return (YES == NoUndefined); }

  bool hasStackSet() const { return (Unknown != ExecStack); }

  bool hasExecStack() const { return (YES == ExecStack); }

  bool hasInitFirst() const { return InitFirst; }

  bool hasMulDefs() const { return (Unknown != MulDefs); }

  bool isMulDefs() const { return (YES == MulDefs); }

  bool hasNoCopyReloc() const { return NoCopyReloc; }

  bool hasRelro() const { return Relro; }

  bool hasNow() const { return Now; }

  bool getTextRelocsAllowed() const { return TextRelocsAllowed; }

  void disableNow() { Now = false; }

  bool hasGlobal() const { return Global; }

  uint64_t getCommPageSize() const { return *CommPageSize; }

  uint64_t getMaxPageSize() const { return *MaxPageSize; }

  bool hasMaxPageSize() const {
    if (MaxPageSize)
      return true;
    return false;
  }

  bool hasCommPageSize() const {
    if (CommPageSize)
      return true;
    return false;
  }

  bool hasNoDelete() const { return NoDelete; }

  bool hasForceBTI() const { return ForceBTI; }

  bool hasForcePACPLT() const { return ForcePACPLT; }

  bool hasEhFrameHdr() const { return CreateEhFrameHdr; }
  bool isEhFrameHdrSet() const { return CreateEhFrameHdrSet; }

  void setSFrameHdr(bool Enabled = true) { CreateSFrameHdr = Enabled; }

  bool hasSFrameHdr() const { return CreateSFrameHdr; }

  // -n, --nmagic
  void setNMagic(bool Enabled = true) { NMagic = Enabled; }

  bool getNmagic() const { return NMagic; }

  // -N, --omagic
  void setOMagic(bool Enabled = true) { OMagic = Enabled; }

  bool isOMagic() const { return OMagic; }

  // -S, --strip-debug
  void setStripDebug(bool Enabled = true) { StripDebug = Enabled; }

  bool getStripDebug() const { return StripDebug; }

  void setCompressDebugSections(llvm::DebugCompressionType Type) {
    CompressDebugSections = Type;
  }
  llvm::DebugCompressionType getCompressDebugSections() const {
    return CompressDebugSections;
  }

  // -E, --export-dynamic
  void setExportDynamic(bool Enabled = true) { ExportDynamic = Enabled; }

  bool getExportDynamic() const { return ExportDynamic; }

  // --warn-shared-textrel
  void setWarnSharedTextrel(bool Enabled = true) {
    WarnSharedTextrel = Enabled;
  }

  bool getWarnSharedTextrel() const { return WarnSharedTextrel; }

  // --no-warn-rwx-segments
  void setWarnRWXSegments(bool V = true) { WarnRWXSegments = V; }

  bool getWarnRWXSegments() const { return WarnRWXSegments; }

  void setDefineCommon(bool Enabled = true) { DefineCommon = Enabled; }

  bool isDefineCommon() const { return DefineCommon; }

  void setFatalWarnings(bool Enabled = true) { FatalWarnings = Enabled; }

  bool isFatalWarnings() const { return FatalWarnings; }

  void setWarningsAsErrors(bool Enabled = true) { WarningsAsErrors = Enabled; }

  bool isWarningsAsErrors() const { return WarningsAsErrors; }

  void setLTOOptRemarksFile(bool Enabled = false) {
    LTOOptRemarksFile = Enabled;
  }

  bool hasLTOOptRemarksFile() const { return LTOOptRemarksFile; }

  void setLTOOptRemarksDisplayHotness(llvm::StringRef Value) {
    if (!Value.empty())
      LTOOptRemarksDisplayHotness = true;
    else
      LTOOptRemarksDisplayHotness = false;
  }

  bool hasLTOOptRemarksDisplayHotness() const {
    return LTOOptRemarksDisplayHotness;
  }

  std::set<std::string> &getExcludeLTOFiles() { return ExcludeLTOFiles; }

  std::set<std::string> &getIncludeLTOFiles() { return IncludeLTOFiles; }

  StripSymbolMode getStripSymbolMode() const { return StripSymbols; }

  void setStripSymbols(StripSymbolMode Mode) { StripSymbols = Mode; }

  void setNoStdlib(bool Enabled = true) { NoStdlib = Enabled; }

  bool getNostdlib() const { return NoStdlib; }

  void setShared() { HasShared = true; }

  bool hasShared() const { return HasShared; }

  void setCref(bool Enabled = true) { Cref = Enabled; }

  void setNewDTags(bool Enabled = true) { NewDTags = Enabled; }

  bool hasNewDTags() const { return NewDTags; }

  void setGCCref(std::string SymbolName) { GcCrefSym = SymbolName; }

  // LTO Functions, -flto --flto-options
  void setLTO(bool Enabled = false) { Lto = Enabled; }

  bool hasLTO() const { return Lto; }

  void setFatLTOObjects(bool V = true) { FatLTOObjects = V; }

  bool hasFatLTOObjects() const { return FatLTOObjects; }

  void setLocalSymbolsInLTOInputs(bool V = true) {
    LocalSymbolsInLTOInputs = V;
  }

  bool hasLocalSymbolsInLTOInputs() const { return LocalSymbolsInLTOInputs; }

  void setLTOOptions(llvm::StringRef OptionType);

  void addLTOCodeGenOptions(std::string O);

  void setSaveTemps(bool Enabled) { Savetemps = Enabled; }

  bool getSaveTemps() const { return Savetemps; }

  void setSaveTempsDir(const std::string &S) { SaveTempsDir = S; }

  const std::optional<std::string> &getSaveTempsDir() const {
    return SaveTempsDir;
  }

  bool preserveAllLTO() const;

  bool preserveSymbolsLTO() const;

  bool disableLTOLinkOrder() const;

  std::vector<llvm::StringRef> getLTOOptionsAsString() const;

  const std::vector<std::string> &getUnparsedLTOOptions() const {
    return UnparsedLTOOptions;
  }

  const std::optional<std::string> &getLTOObjPath() const { return LTOObjPath; }
  void setLTOObjPath(const std::string &V) { LTOObjPath = V; }

  void setThinLTOJobs(llvm::StringRef V) { ThinLTOJobs = V; }
  llvm::StringRef getThinLTOJobs() const { return ThinLTOJobs; }

  void setLTOPartitions(unsigned V) { LTOPartitions = V; }
  unsigned getLTOPartitions() const { return LTOPartitions; }

  void getSymbolsFromFile(llvm::StringRef Filename, std::vector<std::string> &);

  void setCopyFarCallsFromFile(std::string File) {
    CopyFarCallsFromFile = File;
  }

  std::string getCopyFarCallsFromFile() const { return CopyFarCallsFromFile; }

  bool hasNoCopyFarCallsFromFile() const {
    return CopyFarCallsFromFile.empty();
  }

  /// No reuse of trampolines file.
  bool hasNoReuseOfTrampolinesFile() const {
    return NoReuseOfTrampolinesFile.empty();
  }

  std::string getNoReuseOfTrampolinesFile() const {
    return NoReuseOfTrampolinesFile;
  }

  void setNoReuseOfTrampolinesFile(std::string File) {
    NoReuseOfTrampolinesFile = File;
  }

  bool getCref() { return Cref; }

  bool getCref() const { return Cref; }

  CrefTableType &getCrefTable() { return CrefTable; }

  const CrefTableType &getCrefTable() const { return CrefTable; }

  const std::string &getGCCref() const { return GcCrefSym; }

  // --use-move-veneer
  void setUseMovVeneer(bool Enabled = true) { UseMovVeneer = Enabled; }

  bool getUseMovVeneer() const { return UseMovVeneer; }

  // --pic-veneer
  void setPicVeneer(bool Enabled = true) { PicVeneer = Enabled; }

  bool getPicVeneer() const { return PicVeneer; }

  void setMergeEXIDXEntries(bool Merge) { MergeEXIDXEntries = Merge; }

  bool getMergeEXIDXEntries() const { return MergeEXIDXEntries; }

  // -M, --print-map
  void setPrintMap(bool Enabled = true) { PrintMap = Enabled; }

  bool getPrintMap() const { return PrintMap; }

  void setWarnMismatch(bool Enable) { WarnMismatch = Enable; }

  bool getWarnMismatch() const { return WarnMismatch; }

  // --gc-sections
  void setGCSections(bool Enabled = true) { GCSections = Enabled; }

  bool getGcSections() const { return GCSections; }

  // --print-gc-sections
  void setPrintGCSections(bool Enabled = true) { PrintGCSections = Enabled; }

  bool getPrintGCSections() const { return PrintGCSections; }

  void setICFMode(ICFMode Mode) { ICF = Mode; }
  bool icfEnabled() const { return ICF != ICFMode::None; }

  void setPrintICFSections(bool Enable = true) { PrintICFSections = Enable; }
  bool getPrintICFSections() const { return PrintICFSections; }

  // --plugin-activity-file
  void setPluginActivityLogFile(llvm::StringRef File) {
    PluginActivityLogFile = File.str();
  }

  const std::optional<std::string> &getPluginActivityLogFile() const {
    return PluginActivityLogFile;
  }

  // --archive-member-report
  void setArchiveMemberReportFile(llvm::StringRef File) {
    ArchiveMemberReportFile = File.str();
  }

  const std::optional<std::string> &getArchiveMemberReportFile() const {
    return ArchiveMemberReportFile;
  }

  // --emit-symbol-resolution-report
  void setSymbolResolutionReportFile(llvm::StringRef File) {
    SymbolResolutionReportFile = File.str();
  }

  const std::optional<std::string> &getSymbolResolutionReportFile() const {
    return SymbolResolutionReportFile;
  }

  bool shouldEmitSymbolResolutionReport() const {
    return SymbolResolutionReportFile.has_value();
  }

  // --ld-generated-unwind-info
  void setGenUnwindInfo(bool Enabled = true) { GenUnwindInfo = Enabled; }

  bool getGenUnwindInfo() const { return GenUnwindInfo; }

  // --Map <file>
  std::string getMapFile() const { return MapFile; }

  void setMapFile(std::string FileName) { MapFile = FileName; }

  // --TrampolineMap  <file>
  llvm::StringRef getTrampolineMapFile() const { return TrampolineMapFile; }

  void setTrampolineMapFile(llvm::StringRef M) { TrampolineMapFile = M; }

  // -G, max GP size option
  void setGPSize(int Gpsize) { GPSize = Gpsize; }

  int getGPSize() const { return GPSize; }

  // --force-dynamic
  void setForceDynamic() { ForceDynamic = true; }

  bool getForceDynamic() const { return ForceDynamic; }

  // --dynamic-list
  void setDynamicList() { DynamicListEnabled = true; }

  bool hasDynamicList() const { return DynamicListEnabled; }

  void setAllowUndefinedVersion(bool Enable) { AllowUndefinedVersion = Enable; }

  bool getAllowUndefinedVersion() const { return AllowUndefinedVersion; }

  void setDefaultSymver() { DefaultSymver = true; }

  bool hasDefaultSymver() const { return DefaultSymver; }

  unsigned int getHashStyle() const { return HashStyle; }

  void setHashStyle(std::string HashStyleOption);

  // -----  link-in rpath  ----- //
  const RpathListType &getRpathList() const { return RpathList; }
  RpathListType &getRpathList() { return RpathList; }
  RpathRange getRPathRange() {
    return llvm::make_range(RpathList.begin(), RpathList.end());
  }

  // -----  link-in script  ----- //
  const ScriptListType &getScriptList() const { return ScriptList; }
  ScriptListType &getScriptList() { return ScriptList; }

  // ----  forced undefined symbols ---- //
  const UndefSymListType &getUndefSymList() const { return UndefSymList; }
  UndefSymListType &getUndefSymList() { return UndefSymList; }

  // --- --export-dynamic-symbol
  const UndefSymListType &getExportDynSymList() const {
    return ExportDynSymList;
  }
  UndefSymListType &getExportDynSymList() { return ExportDynSymList; }
  UndefSymRange getUndefinedSymbolRange() {
    return llvm::make_range(UndefSymList.begin(), UndefSymList.end());
  }

  // ---- add dynamic symbols from list file ---- //
  const DynListType &getDynList() const { return DynList; }
  DynListType &getDynList() { return DynList; }

  const DynListType &getVersionScripts() const { return VersionScripts; }
  DynListType &getVersionScripts() { return VersionScripts; }

  // ---- remap input file names ---- //
  const RemapInputsType &getRemapInputs() const { return RemapInputs; }
  RemapInputsType &getRemapInputs() { return RemapInputs; }

  /// Apply --remap-inputs rules to \p FileName (first match wins).
  /// Returns the replacement path if a rule matched, or std::nullopt.
  std::optional<std::string> findRemapInput(llvm::StringRef FileName) const;

  const DeadRelocInNonAllocType &getDeadRelocInNonAlloc() const {
    return DeadRelocInNonAllocOverrideList;
  }
  DeadRelocInNonAllocType &getDeadRelocInNonAlloc() {
    return DeadRelocInNonAllocOverrideList;
  }

  // ---- add extern symbols from list file ---- //
  const ExtList &getExternList() const { return ExternList; }
  ExtList &getExternList() { return ExternList; }
  ExtListRange getExternSymbolRange() {
    return llvm::make_range(ExternList.begin(), ExternList.end());
  }

  DynListRange getDynamicSymbolRange() {
    return llvm::make_range(DynList.begin(), DynList.end());
  }

  // -----  filter and auxiliary filter  ----- //
  void setFilter(const std::string &FilterName) { Filter = FilterName; }

  const std::string &getFilter() const { return Filter; }

  bool hasFilter() const { return !Filter.empty(); }

  // -----  exclude libs  ----- //
  ExcludeLIBSType &getExcludeLIBS() { return ExcludeLIBS; }

  bool isInExcludeLIBS(llvm::StringRef ResolvedPath,
                       llvm::StringRef NameSpecPath) const;

  // -- findPos --
  void setMergeStrings(bool MergeStrings) {
    MergeStringsEnabled = MergeStrings;
  }

  bool getMergeStrings() const { return MergeStringsEnabled; }

  void setMergeConstants(bool MergeConstants) {
    MergeConstantsEnabled = MergeConstants;
  }

  bool getMergeConstants() const { return MergeConstantsEnabled; }

  void setLinkerVersionDirectiveEnabled(bool Enable = true) {
    EnableLinkerVersionDirective = Enable;
  }

  bool isLinkerVersionDirectiveEnabled() const {
    return EnableLinkerVersionDirective;
  }

  void setRecordCommandLine(bool Enable = true) { RecordCommandLine = Enable; }

  bool getRecordCommandLine() const { return RecordCommandLine; }

  void setEmitRelocs(bool EmitRelocs) {
    EmitRelocations = EmitRelocs;
    ;
  }

  bool getEmitRelocs() const { return EmitRelocations; }

  void setEmitGNUCompatRelocs(bool Value = true) {
    EmitGNUCompatRelocs = Value;
  }

  bool getEmitGNUCompatRelocs() const { return EmitGNUCompatRelocs; }

  // Align segments to a page boundary by default. Use --no-align-segments
  // to disable it.
  void setAlignSegments(bool Align = true) { PageAlignSegments = Align; }

  bool getAlignSegmentsToPage() const { return PageAlignSegments; }

  PreserveList &getPreserveList() { return PreserveCmdLine; }

  StringListConstRange getCodeGenOptionRange() const {
    return llvm::make_range(CodegenOpts.cbegin(), CodegenOpts.cend());
  }

  StringListConstRange getAsmOptionRange() const {
    return llvm::make_range(AsmOpts.cbegin(), AsmOpts.cend());
  }

  bool hasLTOAsmFile(void) const;

  StringListConstRange ltoAsmFile(void) const;

  void setLTOAsmFile(llvm::StringRef LtoAsmFile);

  bool hasLTOOutputFile(void) const;

  StringListConstRange ltoOutputFile(void) const;

  size_t getLtoAsmFileSize() const { return LTOAsmFile.size(); }

  size_t getLtoOutputFileSize() const { return LTOOutputFile.size(); }

  void setLTOOutputFile(llvm::StringRef LtoAsmFile);

  void setEmulation(std::string E) { Emulation = E; }

  llvm::StringRef getEmulation() const { return Emulation.c_str(); }

  void setLTOUseAs() { LTOUseAs = true; }

  bool getLtoUseAssembler() const { return LTOUseAs; }

  void setLTOOptions(uint32_t LtoOption);

  bool getRosegment() const { return Rosegment; }

  void setROSegment(bool R = false) { Rosegment = R; }

  SeparateSegmentKind getSeparateSegmentKind() const {
    return SeparateSegments;
  }

  void setSeparateSegmentKind(SeparateSegmentKind K) { SeparateSegments = K; }

  bool getVerifyLink() const { return Verify; }

  void setVerifyLink(bool V = true) { Verify = V; }

  void setMapFileWithColor(bool Color = false) { Colormap = Color; }

  bool getColorMap() const { return Colormap; }

  void setInsertTimingStats(bool T) { InsertTimingStats = T; };

  bool getInsertTimingStats() const { return InsertTimingStats; }

  ErrorStyleType getErrorStyle() const;

  bool setErrorStyle(std::string ErrorStyle);

  bool getUseOldRuleMatching() const { return UseOldRuleMatching; }

  void setUseOldRuleMatching(bool B) { UseOldRuleMatching = B; }

  const SymbolRenameMap &getRenameMap() const { return SymbolRenames; }
  SymbolRenameMap &getRenameMap() { return SymbolRenames; }

  const AddressMapType &getAddressMap() const { return AddressMap; }
  AddressMapType &getAddressMap() { return AddressMap; }

  const AddressMapType &getSegmentAddressMap() const {
    return SegmentAddressMap;
  }
  AddressMapType &getSegmentAddressMap() { return SegmentAddressMap; }

  void markSegmentStartUsed(llvm::StringRef Name) {
    UsedSegmentStarts.insert(Name);
  }

  std::optional<uint64_t> segmentStart(llvm::StringRef Name) const {
    auto Address = SegmentAddressMap.find(Name);
    if (Address == SegmentAddressMap.end())
      return std::nullopt;
    return Address->getValue();
  }

  std::optional<uint64_t> sectionStart(llvm::StringRef Name) const {
    auto Address = AddressMap.find(Name);
    if (Address != AddressMap.end())
      return Address->getValue();
    if (Name != ".text" && Name != ".data" && Name != ".bss")
      return std::nullopt;
    llvm::StringRef SegmentName = Name.drop_front();
    auto SegmentAddress = SegmentAddressMap.find(SegmentName);
    if (SegmentAddress == SegmentAddressMap.end() ||
        UsedSegmentStarts.contains(SegmentName))
      return std::nullopt;
    return SegmentAddress->getValue();
  }

  /// image base
  const std::optional<uint64_t> &getImageBase() const { return ImageBase; }

  void setImageBase(uint64_t Value) { ImageBase = Value; }

  /// entry point
  const std::string &getEntry() const;

  void setEntry(const std::string &EntryName);

  bool hasEntry() const;

  llvm::ArrayRef<std::string> getMapStyle() const { return MapStyles; }

  bool setMapStyle(llvm::StringRef MapStyle);

  void setArgs(std::vector<const char *> &Argv) { CommandLineArgs = Argv; }

  const std::vector<const char *> &getArgs() const { return CommandLineArgs; }

  // Take the ownership of the provided argument list and return a non-owning
  // reference.
  llvm::opt::InputArgList &setParsedArgs(llvm::opt::InputArgList ArgList) {
    ParsedArgs = std::move(ArgList);
    return ParsedArgs;
  }

  llvm::opt::InputArgList &getParsedArgs() { return ParsedArgs; }

  // --Threads
  void enableThreads() { EnableThreads = true; }

  void disableThreads() { EnableThreads = false; }

  bool getThreadsEnabled() const { return EnableThreads; }

  void setNumThreads(int N) { NumThreads = N; }

  int getNumThreads() const { return NumThreads; }

  // SymDef File.
  void setSymDef(bool Enable = true) { SymDef = Enable; }

  bool getSymDef() const { return SymDef; }

  void setAllowBSSMixing(bool Enable = true) { AllowBSSMixing = Enable; }
  bool getAllowBssMixing() const { return AllowBSSMixing; }

  void setAllowBSSConversion(bool Enable = true) {
    AllowBSSConversion = Enable;
  }
  bool getAllowBssConversion() const { return AllowBSSConversion; }

  void setSymDefFile(std::string S) {
    setSymDef();
    SymDefFile = S;
  }

  std::string getSymDefFile() const { return SymDefFile; }

  bool setSymDefFileStyle(llvm::StringRef S) {
    SymDefFileStyle = S;
    return (SymDefFileStyle.lower() == "provide" ||
            SymDefFileStyle.lower() == "default");
  }

  llvm::StringRef getSymDefFileStyle() const { return SymDefFileStyle; }

  bool getFixCortexA53Erratum843419() const { return FixCortexA53Errata843419; }

  void setFixCortexA53Errata843419(bool EnableErrata = true) {
    FixCortexA53Errata843419 = EnableErrata;
  }

  void setBuildCRef() { BuildCref = true; }

  bool getBuildCRef() const { return BuildCref; }

  void setVerify(llvm::StringRef VerifyType);

  uint32_t getVerify() const { return DiagEngine->getPrinter()->getVerify(); }

  std::set<std::string> &getVerifyRelocList() { return RelocVerify; }

  // --------------------ROPI/RWPI Support -----------------------------
  bool hasRWPI() const { return RWPI; }

  void setRWPI() { RWPI = true; }

  bool hasROPI() const { return ROPI; }

  void setROPI() { ROPI = true; }

  enum class Target2Policy { Abs, Rel, GotRel };

  void setTarget2Policy(Target2Policy Value) { Target2 = Value; }

  Target2Policy getTarget2Policy() const { return Target2; }

  // --------------------AArch64 execute-only Support ------------------

  bool hasExecuteOnlySegments() const { return ExecuteOnly; }
  void setExecuteOnlySegments() { ExecuteOnly = true; }

  // -------------------Unresolved Symbol Policy -----------------------
  bool setUnresolvedSymbolPolicy(llvm::StringRef O) {
    ReportUndefPolicy = O;
    return (O == "ignore-all" || O == "report-all" ||
            O == "ignore-in-object-files" || O == "ignore-in-shared-libs");
  }

  bool setOrphanHandlingMode(llvm::StringRef O) {
    OrphanHandling = llvm::StringSwitch<OrphanMode>(O)
                         .CaseLower("error", OrphanMode::Error)
                         .CaseLower("warn", OrphanMode::Warn)
                         .CaseLower("place", OrphanMode::Place)
                         .Default(OrphanMode::Invalid);

    if (OrphanHandling == OrphanMode::Invalid)
      return false;
    return true;
  }

  llvm::StringRef getReportUndefPolicy() const { return ReportUndefPolicy; }
  OrphanMode getOrphanMode() const { return OrphanHandling; }

  // ------------------- ThinLTO Cache Support -------------------------
  bool isLTOCacheEnabled() const {
    return LTOOptions & LTOOptionType::LTOCacheEnabled;
  }
  llvm::StringRef getLTOCacheDirectory() const { return LTOCacheDirectory; }

  //--------------------Timing statistics--------------------------------
  // --print-stats
  bool printTimingStats(const char *TimeRegion = nullptr) const;

  void setPrintTimingStats() { PrintTimeStats = true; }

  bool getAllUserPluginStatsRequested() const {
    return PrintAllUserPluginTimeStats;
  }

  // --emit-stats <file>
  std::string getTimingStatsFile() const { return TimingStatsFile; }

  void setTimingStatsFile(std::string StatsFile) {
    TimingStatsFile = StatsFile;
  }
  //--------------------Plugin Config--------------------------------
  void addPluginConfig(const std::string &Config) {
    PluginConfig.push_back(Config);
  }

  const std::vector<std::string> &getPluginConfig() const {
    return PluginConfig;
  }

  // ------------------Demangle Style----------------------------------
  bool setDemangleStyle(llvm::StringRef Option);

  bool shouldDemangle() const { return Demangle; }

  // -----------------Arch specific checking --------------------------
  bool getValidateArchOptions() const { return ValidateArchOpts; }

  void setValidateArchOptions() { ValidateArchOpts = true; }

  void setABIString(llvm::StringRef ABI) { ABIString = ABI; }

  llvm::StringRef getABIString() const { return ABIString; }

  // ----------------- Disable Guard ------------------------
  void setDisableGuardForWeakUndefs() { DisableGuardForWeakUndefs = true; }

  bool getDisableGuardForWeakUndefs() const {
    return DisableGuardForWeakUndefs;
  }

  void setRISCVRelax(bool Value = true) { RiscvRelax = Value; }

  bool getRISCVRelax() const { return RiscvRelax; }

  void setRelax(bool Value) { ShouldRelax = Value; }

  bool getRelax() const { return ShouldRelax; }

  void setRISCVZeroRelax(bool Relax) { RiscvZeroRelax = Relax; }

  bool getRISCVZeroRelax() const { return RiscvZeroRelax; }

  void setRISCVGPRelax(bool Relax) { RiscvGPRelax = Relax; }

  bool getRISCVGPRelax() const { return RiscvGPRelax; }

  void setRISCVRelaxToC(bool Value = true) { RiscvRelaxToC = Value; }

  bool getRISCVRelaxToC() const { return RiscvRelaxToC; }

  void setRISCVRelaxXqci(bool Value) { RiscvRelaxXqci = Value; }

  bool getRISCVRelaxXqci() const { return RiscvRelaxXqci; }

  void setRISCVRelaxTLSDESC(bool Value) { RiscvRelaxTLSDESC = Value; }

  bool getRISCVRelaxTLSDESC() const { return RiscvRelaxTLSDESC; }

  void setRISCVRelaxTbljal(RISCVRelaxTbljalMode Mode) {
    RiscvRelaxTbljal = Mode;
  }

  bool getRISCVRelaxTbljal() const {
    return RiscvRelaxTbljal != RISCVRelaxTbljalMode::None;
  }

  RISCVRelaxTbljalMode getRISCVRelaxTbljalMode() const {
    return RiscvRelaxTbljal;
  }

  bool getRISCVRelaxTbljalToXqccmt() const {
    return RiscvRelaxTbljal == RISCVRelaxTbljalMode::Xqccmt;
  }

  void setRISCVRelaxGOT(bool Value) { RiscvRelaxGOT = Value; }

  bool getRISCVRelaxGOT() const { return RiscvRelaxGOT; }

  bool getWarnCommon() const { return WarnCommon; }

  void setWarnCommon() { WarnCommon = true; }

  void setAllowIncompatibleSectionsMix(bool F) {
    AllowIncompatibleSectionsMix = F;
  }

  bool getAllowIncompatibleSectionsMix() const {
    return AllowIncompatibleSectionsMix;
  }

  void setShowProgressBar() { ProgressBar = true; }

  bool getShowProgressBar() const { return ProgressBar; }

  void setRecordInputfiles() { RecordInputFiles = true; }

  void setCompressReproduceTar() { CompressReproduceTar = true; }

  bool getCompressReproduceTar() const { return CompressReproduceTar; }

  void setHasMappingFile(bool HasMap) { HasMappingFile = HasMap; }

  bool hasMappingFile() const { return HasMappingFile; }

  void setMappingFileName(const std::string &File) { MappingFileName = File; }

  const std::string &getMappingFileName() const { return MappingFileName; }

  void setChroot(llvm::StringRef C) { Chroot = C.str(); }

  llvm::StringRef getChroot() const { return Chroot; }

  bool getRecordInputFiles() const { return RecordInputFiles; }

  bool getDumpMappings() const { return DumpMappings; }

  void setDumpMappings(bool Dump) { DumpMappings = Dump; }

  void setMappingDumpFile(const std::string Dump) { MappingDumpFile = Dump; }

  const std::string getMappingDumpFile() const { return MappingDumpFile; }

  const std::string getResponseDumpFile() const { return ResponseDumpFile; }

  void setResponseDumpFile(const std::string Dump) { ResponseDumpFile = Dump; }

  void setDumpResponse(bool Dump) { DumpResponse = true; }

  bool getDumpResponse() const { return DumpResponse; }

  void setTarFile(const std::string Filename) { TarFile = Filename; }

  const std::string getTarFile() const { return TarFile; }

  void setDisplaySummary() { DisplaySummary = true; }

  bool getDisplaySummary() const { return DisplaySummary; }

  void setSymbolTracingRequested() { SymbolTracingRequested = true; }

  bool isSymbolTracingRequested() const {
    return SymbolTracingRequested ||
           DiagEngine->getPrinter()->isVerboseLevel2();
  }

  void setSectionTracingRequested() { SectionTracingRequested = true; }

  bool isSectionTracingRequested() const {
    return SectionTracingRequested ||
           DiagEngine->getPrinter()->isVerboseLevel2();
  }

  void setPluginTracingRequested() { PluginTracingRequested = true; }

  bool isPluginTracingRequested() const { return PluginTracingRequested; }

  // --------------Dynamic Linker-------------------------
  bool hasDynamicLinker() const { return DynamicLinkerEnabled; }

  void setHasDynamicLinker(bool Val) { DynamicLinkerEnabled = Val; }

  // -------------Default Map Styles ------------------------
  std::string getDefaultMapStyle() const { return DefaultMapStyle; }

  void setDefaultMapStyle(std::string Style) { DefaultMapStyle = Style; }

  bool isDefaultMapStyleText() const;

  bool isDefaultMapStyleYAML() const;

  // --unique-output-sections
  bool shouldEmitUniqueOutputSections() const {
    return EmitUniqueOutputSections;
  }

  void setEmitUniqueOutputSections(bool Emit) {
    EmitUniqueOutputSections = Emit;
  }

  // --reproduce-on-fail support
  void setReproduceOnFail(bool V) { RecordInputFilesOnFail = V; }

  bool isReproduceOnFail() const { return RecordInputFilesOnFail; }

  // -- enable relaxation on hexagon ----
  void enableRelaxation() { ScriptRelaxationEnabled = true; }

  bool isLinkerRelaxationEnabled() const { return ScriptRelaxationEnabled; }

  void setFatalInternalErrors(bool Enabled) { FatalInternalErrors = Enabled; }

  // Returns true if internal errors should be considered fatal.
  bool isFatalInternalErrors() const { return FatalInternalErrors; }

  // ----------------- --trace-merge-strings options --------------------------
  enum MergeStrTraceType { NONE, ALL, ALLOC, SECTIONS };

  MergeStrTraceType getMergeStrTraceType() const { return MergeStrTraceValue; }

  void addMergeStrTraceSection(const std::string Section) {
    MergeStrSectionsToTrace.push_back(llvm::Regex(Section));
  }

  bool shouldTraceMergeStrSection(const ELFSection *S) const;

  // --trace-linker-script
  bool shouldTraceLinkerScript() const;

  // The return value indicates whether MapStyles changed.
  bool checkAndUpdateMapStyleForPrintMap();

  void enableGlobalStringMerge() { GlobalMergeNonAllocStrings = true; }

  bool shouldGlobalStringMerge() const { return GlobalMergeNonAllocStrings; }

  // --keep-labels
  void setKeepLabels() { KeepLabels = true; }

  bool shouldKeepLabels() const { return KeepLabels; }

  // --check-sections
  void setEnableCheckSectionOverlaps() { EnableOverlapChecks = true; }

  // --no-check-sections
  void setDisableCheckSectionOverlaps() { EnableOverlapChecks = false; }

  bool getDoCheckOverlaps() const { return EnableOverlapChecks; }

  // --relax=<regex> support
  bool isLinkerRelaxationEnabled(llvm::StringRef Name) const;

  void addRelaxSection(llvm::StringRef Name);

  void setThinArchiveRuleMatchingCompatibility() {
    ThinArchiveRuleMatchingCompat = true;
  }

  bool isThinArchiveRuleMatchingCompatibilityEnabled() const {
    return ThinArchiveRuleMatchingCompat;
  }

  // --sort-common support
  void setSortCommon() { SortCommon = SortCommonSymbols::DescendingAlignment; }

  bool setSortCommon(llvm::StringRef Value) {
    if (Value.lower() == "ascending") {
      SortCommon = SortCommonSymbols::AscendingAlignment;
      return true;
    }
    if (Value.lower() == "descending") {
      SortCommon = SortCommonSymbols::DescendingAlignment;
      return true;
    }
    return false;
  }

  bool isSortCommonEnabled() const { return !!SortCommon; }

  bool isSortCommonSymbolsAscendingAlignment() const {
    return isSortCommonEnabled() &&
           SortCommon.value() == SortCommonSymbols::AscendingAlignment;
  }

  bool isSortCommonSymbolsDescendingAlignment() const {
    return isSortCommonEnabled() &&
           SortCommon.value() == SortCommonSymbols::DescendingAlignment;
  }

  // --sort-section support
  bool setSortSection(llvm::StringRef Value) {
    if (Value.lower() == "alignment") {
      SortSection = SortSection::Alignment;
      return true;
    }
    if (Value.lower() == "name") {
      SortSection = SortSection::Name;
      return true;
    }
    return false;
  }

  bool isSortSectionEnabled() const { return !!SortSection; }

  bool isSortSectionByName() const {
    return isSortSectionEnabled() && SortSection.value() == SortSection::Name;
  }

  bool isSortSectionByAlignment() const {
    return isSortSectionEnabled() &&
           SortSection.value() == SortSection::Alignment;
  }

  // --print-memory-usage support
  bool shouldPrintMemoryUsage() const { return PrintMemoryUsage; }

  void setShowPrintMemoryUsage(bool ShowUsage) { PrintMemoryUsage = ShowUsage; }

  void setLinkLaunchDirectory(std::string Dir) { LinkLaunchDirectory = Dir; }

  std::string getLinkLaunchDirectory() const { return LinkLaunchDirectory; }

  // -------------------------- Build ID support -------------
  void setDefaultBuildID() { BuildID = true; }

  void setBuildIDValue(llvm::StringRef Val) {
    BuildID = true;
    BuildIDValue = Val;
  }

  bool isBuildIDEnabled() const { return BuildID; }

  bool hasBuildIDValue() const { return !!BuildIDValue; }

  llvm::StringRef getBuildID() const { return BuildIDValue.value(); }

  void setIgnoreUnknownOptions() { IgnoreUnknownOptions = true; }

  bool shouldIgnoreUnknownOptions() const { return IgnoreUnknownOptions; }

  void setUnknownOptions(const std::vector<std::string> &Opts) {
    UnknownOptions = Opts;
  }

  const std::vector<std::string> &getUnknownOptions() const {
    return UnknownOptions;
  }

  void enableShowRMSectNameInDiag() { ShowRMSectNameInDiag = true; }

  bool shouldShowRMSectNameInDiag() const { return ShowRMSectNameInDiag; }

  // default plugins
  bool getUseDefaultPlugins() const { return UseDefaultPlugins; }

  void setNoDefaultPlugins() { UseDefaultPlugins = false; }

private:
  bool appendMapStyle(const std::string MapStyle);
  // Parses and applies a `-z dead-reloc-in-nonalloc=<section_glob>=<value>`
  // option value (the part after "dead-reloc-in-nonalloc=").
  eld::Expected<void> addDeadRelocInNonAllocOption(llvm::StringRef Value);
  enum Status { YES, NO, Unknown };
  std::string LinkerPath;
  std::string DefaultLDScript;
  std::string Dyld;
  std::string DtInit;
  std::string DtFini;
  std::optional<std::string> OutputFileName;
  Status ExecStack = Unknown;           // execstack, noexecstack
  Status NoUndefined = Unknown;         // defs, --no-undefined
  Status MulDefs = Unknown;             // muldefs, --allow-multiple-definition
  std::optional<uint64_t> CommPageSize; // common-page-size=value
  std::optional<uint64_t> MaxPageSize;  // max-page-size=value
  bool CombReloc = true;                // combreloc, nocombreloc
  bool Global = false;                  // z,global
  bool InitFirst = false;               // initfirst
  bool NoCopyReloc = false;             // nocopyreloc
  bool Relro = false;                   // relro, norelro
  bool Now = false;                     // lazy, now
  bool Symbolic = false;                // --Bsymbolic
  bool TextRelocsAllowed = false;       // --z notext
  bool SymbolicFunctions = false;       // --Bsymbolic-functions
  bool Group = false;
  bool PIE = false;
  bool ColorEnabled = true;      // --color[=true,false,auto]
  bool CreateEhFrameHdr = false; // --eh-frame-hdr
  bool CreateEhFrameHdrSet = false;
  bool CreateSFrameHdr = false;              // --sframe-hdr
  bool OMagic = false;                       // -N, --omagic
  bool NMagic = false;                       // -n, --nmagic
  bool StripDebug = false;                   // -S, --strip-debug
  llvm::DebugCompressionType CompressDebugSections =
      llvm::DebugCompressionType::None;      // --compress-debug-sections
  bool ExportDynamic = false;                //-E, --export-dynamic
  bool WarnSharedTextrel = false;            // --warn-shared-textrel
  bool WarnRWXSegments = true;               // --no-warn-rwx-segments
  bool WarnCommon = false;                   // --warn-common
  bool DefineCommon = false;                 // -d, -dc, -dp
  bool FatalWarnings = false;                // --fatal-warnings
  bool WarningsAsErrors = false;             // -Werror
  bool LTOOptRemarksFile = false;            // --opt-record-file
  bool LTOOptRemarksDisplayHotness = false;  // --display-hotness-remarks
  bool NoStdlib = false;                     // -nostdlib
  bool PrintMap = false;                     // --print-map
  bool WarnMismatch = true;                  // --[no-]warn-mismatch
  bool UseOldRuleMatching = false;           // --use-old-rule-matching
  bool GCSections = false;                   // --gc-sections
  bool PrintGCSections = false;              // --print-gc-sections
  ICFMode ICF = ICFMode::None;       // --icf
  bool PrintICFSections = false;     // --print-icf-sections
  bool GenUnwindInfo = true;         // --ld-generated-unwind-info
  bool ForceDynamic = false;         // --force-dynamic
  bool DynamicListEnabled = false;   // --dynamic-list flag
  bool AllowUndefinedVersion = true; // --[no-]undefined-version
  bool DefaultSymver = false;        // --default-symver
  bool HasDyld = false;              // user set dynamic linker ?
  bool NoInhibitExec = false;        //--noinhibit-exec
  bool NoGnuStack = false;           //--nognustack
  bool NoTrampolines = false;        //--no-trampolines
  bool MergeStringsEnabled = true;   //--merge-strings
  bool MergeConstantsEnabled = true; //--merge-constants
  bool EmitRelocations = false;      //--emit-relocs
  bool EmitGNUCompatRelocs = false;  // --emit-gnu-compat-relocs
  bool Cref = false;                 // --cref
  bool BuildCref = false;            // noflag, buildCRef
  bool UseMovVeneer = false;         // --use-mov-veneer
  bool PicVeneer = false;            // --pic-veneer
  bool MergeEXIDXEntries = true;     // --[no-]merge-exidx-entries
  bool NoDelete = false;             // -z nodelete
  bool NewDTags = false;             //--enable(disable)-new-dtags
  bool WarnOnce = false;             // --warn-once
  bool ForceBTI = false;             // -z force-bti
  bool ForcePACPLT = false;          // -z pac-plt
  uint32_t GPSize = 8;               // -G, --gpsize
  bool Lto = false;
  bool FatLTOObjects = false;                    // --fat-lto-objects
  bool LocalSymbolsInLTOInputs = false;          // --lto-linker-scripts
  bool LTOUseAs = false;                         // -flto-use-as
  StripSymbolMode StripSymbols = KeepAllSymbols; // Strip symbols ?
  bool PageAlignSegments = true;    // Does the linker need to align segments to
                                    // a page.
  bool HasShared = false;           // -shared
  unsigned int HashStyle = SystemV; // HashStyle
  bool Savetemps = false;           // --save-temps
  std::optional<std::string> SaveTempsDir; // --save-temps=
  bool Rosegment = false; // merge read only with readonly/execute segments.
  SeparateSegmentKind SeparateSegments =
      SeparateSegmentKind::None; // -z separate-code
  std::optional<std::string> LTOObjPath; // --lto-obj-path=
  std::vector<std::string>
      UnparsedLTOOptions;  // Unparsed --flto-options, to pass to plugin.
  uint32_t LTOOptions = 0; // --flto-options
  llvm::StringRef ThinLTOJobs;     // --thinlto-jobs=
  unsigned LTOPartitions = 1;      // --lto-partitions=
  bool Verify = true;              // Linker verifies output file.
  bool Colormap = false;           // Map file with color.
  bool EnableThreads = true;       // threads enabled ?
  uint32_t NumThreads = 1;         // thread count
  bool SymDef = false;             // --symdef
  std::string SymDefFile;          // --symdef-file
  llvm::StringRef SymDefFileStyle; // --symdef-style
  bool AllowBSSMixing = false;     // --disable-bss-mixing
  bool AllowBSSConversion = false; // --disable-bss-conversion
  bool FixCortexA53Errata843419 = false;         // --fix-cortex-a53-843419
  bool RWPI = false;                             // --frwpi
  bool ROPI = false;                             // --fropi
  Target2Policy Target2 = Target2Policy::GotRel; // --target2
  bool ExecuteOnly = false;                      // --execute-only
  bool PrintTimeStats = false;                   // --print-stats
  bool PrintAllUserPluginTimeStats = false;
  bool Demangle = true;                   // --demangle-style
  bool ValidateArchOpts = false;          // check -mabi with backend
  bool DisableGuardForWeakUndefs = false; // hexagon specific option to
                                          // disable guard functionality.
  bool RiscvRelax = true;                 // enable riscv relaxation
  bool ShouldRelax = false; // x86-64 GOTPCRELX relaxation (opt-in via --relax)
  bool RiscvZeroRelax = true;             // Zero-page relaxation
  bool RiscvGPRelax = true;               // GP relaxation
  bool RiscvRelaxToC = true;     // enable riscv relax to compressed code
  bool RiscvRelaxXqci = false;   // enable riscv relaxations for xqci
  bool RiscvRelaxTLSDESC = true; // enable riscv relaxations for TLSDESC
  RISCVRelaxTbljalMode RiscvRelaxTbljal =
      RISCVRelaxTbljalMode::None; // enable Zcmt/Xqccmt table jump relaxation
  bool RiscvRelaxGOT = true;      // enable RISC-V GOT load relaxations
  bool AllowIncompatibleSectionsMix = false; // Allow incompatibleSections;
  bool ProgressBar = false;                  // Show progressbar.
  bool RecordInputFiles = false;             // --reproduce
  bool RecordInputFilesOnFail = false;       // --reproduce-on-fail
  bool CompressReproduceTar = false;         // --reproduce-compressed
  bool DisplaySummary = false;      // display linker run summary
  bool HasMappingFile = false;      // --Mapping-file
  bool DumpMappings = false;        // --Dump-Mapping-file
  bool DumpResponse = false;        // --Dump-Response-file
  bool InsertTimingStats = false;   // --emit-timing-stats-in-output
  bool FatalInternalErrors = false;      // --fatal-internal-errors
  bool EnableLinkerVersionDirective = false; // --enable/disable-linker-version
  bool RecordCommandLine = false;            // --{no-,}record-command-line

  RpathListType RpathList;
  ScriptListType ScriptList;
  UndefSymListType UndefSymList;     // -u
  UndefSymListType ExportDynSymList; // --export-dynamic-symbol
  DynListType DynList;               // --dynamic-list files
  DynListType VersionScripts;        // --version-script files
  DynListType ExternList;            // --extern-list files
  RemapInputsType RemapInputs;       // --remap-inputs entries
  DeadRelocInNonAllocType DeadRelocInNonAllocOverrideList;
  std::string Filter;
  std::string MapFile; // Mapfile
  std::string TarFile; // --reproduce output tarfile name
  std::string TimingStatsFile;
  std::optional<std::string> PluginActivityLogFile; // --plugin-activity-file output path
  std::optional<std::string>
      ArchiveMemberReportFile;           // --archive-member-report output path
  std::optional<std::string>
      SymbolResolutionReportFile; // --emit-symbol-resolution-report output path
  std::string MappingFileName;           // --Mapping-file
  std::string Chroot;                    // --chroot
  std::string MappingDumpFile;           // --dump-mapping-file
  std::string ResponseDumpFile;          // --dump-response-file
  llvm::StringMap<int32_t> InputFileMap; // InputFile Map
  std::vector<llvm::Regex> SymbolTrace;
  std::vector<llvm::Regex> RelocTrace;
  std::vector<llvm::Regex> SectionTrace;
  std::vector<llvm::Regex> PluginTrace;
  std::vector<std::string> SymbolsToTrace;
  std::vector<std::string> SectionsToTrace;
  std::vector<std::string> RelocsToTrace;
  std::vector<std::string> PluginsToTrace;
  std::vector<llvm::Regex> MergeStrSectionsToTrace;
  MergeStrTraceType MergeStrTraceValue = MergeStrTraceType::NONE;
  std::set<std::string> RelocVerify;
  std::set<std::string> ExcludeLTOFiles;
  std::set<std::string> IncludeLTOFiles;
  PreserveList PreserveCmdLine;
  std::vector<std::string> CodegenOpts;
  std::vector<std::string> AsmOpts;
  CrefTableType CrefTable;
  std::string GcCrefSym;
  std::string Emulation;
  std::string CopyFarCallsFromFile;
  std::string NoReuseOfTrampolinesFile;
  std::string SoName;
  ExcludeLIBSType ExcludeLIBS;
  ErrorStyleType ErrorStyle = gnu;
  std::vector<std::string> LTOAsmFile;
  std::vector<std::string> LTOOutputFile;
  std::optional<uint64_t> ImageBase; // --image-base=value
  std::string Entry;
  SymbolRenameMap SymbolRenames;
  AddressMapType AddressMap;
  AddressMapType SegmentAddressMap;
  llvm::StringSet<> UsedSegmentStarts;
  std::vector<const char *> CommandLineArgs;
  // A saved copy of parsed options. These options are saved here *the first
  // time* the driver is created, to be used later. Depending on various
  // factors, the driver may be generic (GnuLdDriver) or target-specific. Since
  // option ID depent on the option table used when parsing, the same option
  // table must be used when accessing these options. In practice, only generic
  // options may be used this way because the initial driver can be the generic
  // one.
  llvm::opt::InputArgList ParsedArgs;
  llvm::StringRef ReportUndefPolicy;
  OrphanMode OrphanHandling = OrphanMode::Place;
  std::string LTOCacheDirectory = "";
  std::vector<std::string> PluginConfig;
  llvm::StringRef ABIString = "";
  llvm::StringRef TrampolineMapFile; // TrampolineMap
  bool SymbolTracingRequested = false;
  bool SectionTracingRequested = false;
  bool PluginTracingRequested = false;
  std::vector<llvm::StringRef> RequestedTimeRegions;
  DiagnosticEngine *DiagEngine = nullptr;
  bool DynamicLinkerEnabled = true;
  std::string DefaultMapStyle = "txt";
  bool EmitUniqueOutputSections = false; // --unique-output-sections
  bool ScriptRelaxationEnabled = false;  // --relaxation
  llvm::SmallVector<std::string, 8> MapStyles;
  bool GlobalMergeNonAllocStrings = false; // --global-merge-non-alloc-strings
  bool KeepLabels = false;                 // --keep-labels (RISC-V)
  bool EnableOverlapChecks = true; // --check-sections/--no-check-sections
  bool ThinArchiveRuleMatchingCompat = false;
  bool PrintMemoryUsage = false;               // --print-memory-usage
  std::optional<SortCommonSymbols> SortCommon; // --sort-common
  std::optional<SortSection> SortSection;      // --sort-section
  std::vector<llvm::Regex> RelaxSections;
  bool BuildID = false;
  std::optional<llvm::StringRef> BuildIDValue;
  bool IgnoreUnknownOptions = false;
  std::vector<std::string> UnknownOptions;
  std::string LinkLaunchDirectory;
  bool ShowRMSectNameInDiag = false;
  bool UseDefaultPlugins = true;
  bool EmitOutputFile = true;
};

} // namespace eld

#endif
