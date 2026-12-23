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
  eld::Expected<void> setTrace(const char *TraceType);

  bool setRequestedTimingRegions(const char *TimingRegion);

  void setTrace(bool EnableTrace);

  bool traceSymbol(std::string const &PSym) const;

  bool traceSymbol(const LDSymbol &Sym, const ResolveInfo &RI) const;

  bool traceSymbol(const ResolveInfo &RI) const;

  bool traceSection(std::string const &PSym) const;

  bool traceSection(const Section *S) const;

  bool traceReloc(std::string const &RelocName) const;

  bool tracePlugin(std::string const &PluginName) const;

  bool traceLTO(void) const;

  bool codegenOpts(void) const;

  bool asmopts(void) const;

  uint32_t trace() const { return DiagEngine->getPrinter()->trace(); }

  void setBsymbolic(bool PBsymbolic = true) { Bsymbolic = PBsymbolic; }

  bool bsymbolic() const { return Bsymbolic; }

  void setBsymbolicFunctions(bool PBsymbolicFn = true) {
    BsymbolicFunctions = PBsymbolicFn;
  }

  bool bsymbolicFunctions() const { return BsymbolicFunctions; }

  void setPIE(bool PPie = true) { BPIE = PPie; }

  bool isPIE() const { return BPIE; }

  void setBgroup(bool PBgroup = true) { Bgroup = PBgroup; }

  bool bgroup() const { return Bgroup; }

  void setLinkerPath(const std::string &Path) { LinkerPath = Path; }

  const std::string &linkerPath() const { return LinkerPath; }

  void setDyld(const std::string &PDyld) {
    Dyld = PDyld;
    BHasDyld = true;
  }

  std::string soname() const { return SoName; }

  void setSOName(std::string Path) {
    size_t Pos = Path.find_last_of(sys::fs::separator);
    if (std::string::npos == Pos)
      SoName = Path;
    else
      SoName = Path.substr(Pos + 1);
  }

  const std::string &dyld() const { return Dyld; }

  void setDtInit(const std::string &PDtInit) { DtInit = PDtInit; }

  const std::string &dtinit() const { return DtInit; }

  void setDtFini(const std::string &PDtFini) { DtFini = PDtFini; }

  const std::string &dtfini() const { return DtFini; }

  bool hasDyld() const { return BHasDyld; }

  void setOutputFileName(const std::string &PName);

  std::string outputFileName() const {
    if (OutputFileName.has_value())
      return *OutputFileName;
    return "a.out";
  }

  bool hasOutputFileName() const { return OutputFileName.has_value(); }

  void setEmitOutputFile(bool Enable = true) { EmitOutputFile = Enable; }

  bool shouldEmitOutputFile() { return EmitOutputFile; }

  void setVerbose(int8_t PVerbose = 1);

  void setColor(bool PEnabled = true) { BColor = PEnabled; }

  bool color() const { return BColor; }

  void setNoUndefined(bool PEnable = true) {
    NoUndefined = (PEnable ? YES : NO);
  }

  void setNoInhibitExec(bool PEnable);

  bool noInhibitExec() const { return NoInhibitExec; }

  bool noGnuStack() const { return NoGnuStack; }

  void setNoTrampolines() { BNoTrampolines = true; }

  bool noTrampolines() const { return BNoTrampolines; }

  void setMulDefs(bool PEnable = true) { MulDefs = (PEnable ? YES : NO); }

  void setWarnOnce(bool PWarn = true) { BWarnOnce = PWarn; }

  bool warnOnce() const { return BWarnOnce; }

  void setEhFrameHdr(bool PEnable = true) {
    BCreateEhFrameHdr = PEnable;
    BCreateEhFrameHdrSet = true;
  }

  ///  -----  the -z options  -----  ///
  /// \p POption must not have kind ZOption::Unknown; callers are expected to
  /// filter unrecognized -z options themselves.
  eld::Expected<void> addZOption(const eld::ZOption &POption);

  bool hasCombReloc() const { return BCombReloc; }

  bool hasNoUndefined() const { return (Unknown != NoUndefined); }

  bool isNoUndefined() const { return (YES == NoUndefined); }

  bool hasStackSet() const { return (Unknown != ExecStack); }

  bool hasExecStack() const { return (YES == ExecStack); }

  bool hasInitFirst() const { return BInitFirst; }

  bool hasMulDefs() const { return (Unknown != MulDefs); }

  bool isMulDefs() const { return (YES == MulDefs); }

  bool hasNoCopyReloc() const { return BNoCopyReloc; }

  bool hasRelro() const { return BRelro; }

  bool hasNow() const { return BNow; }

  bool textRelocsAllowed() const { return TextRelocsAllowed; }

  void disableNow() { BNow = false; }

  bool hasGlobal() const { return BGlobal; }

  uint64_t commPageSize() const { return *CommPageSize; }

  uint64_t maxPageSize() const { return *MaxPageSize; }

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

  bool hasNoDelete() const { return BNoDelete; }

  bool hasForceBTI() const { return BForceBTI; }

  bool hasForcePACPLT() const { return BForcePACPLT; }

  bool hasEhFrameHdr() const { return BCreateEhFrameHdr; }
  bool isEhFrameHdrSet() const { return BCreateEhFrameHdrSet; }

  void setSFrameHdr(bool PEnable = true) { BCreateSFrameHdr = PEnable; }

  bool hasSFrameHdr() const { return BCreateSFrameHdr; }

  // -n, --nmagic
  void setNMagic(bool PMagic = true) { BNMagic = PMagic; }

  bool nmagic() const { return BNMagic; }

  // -N, --omagic
  void setOMagic(bool PMagic = true) { BOMagic = PMagic; }

  bool isOMagic() const { return BOMagic; }

  // -S, --strip-debug
  void setStripDebug(bool PStripDebug = true) { BStripDebug = PStripDebug; }

  bool stripDebug() const { return BStripDebug; }

  // -E, --export-dynamic
  void setExportDynamic(bool PExportDynamic = true) {
    BExportDynamic = PExportDynamic;
  }

  bool exportDynamic() const { return BExportDynamic; }

  // --warn-shared-textrel
  void setWarnSharedTextrel(bool PWarnSharedTextrel = true) {
    BWarnSharedTextrel = PWarnSharedTextrel;
  }

  bool warnSharedTextrel() const { return BWarnSharedTextrel; }

  // --no-warn-rwx-segments
  void setWarnRWXSegments(bool V = true) { BWarnRWXSegments = V; }

  bool warnRWXSegments() const { return BWarnRWXSegments; }

  void setDefineCommon(bool PEnable = true) { BDefineCommon = PEnable; }

  bool isDefineCommon() const { return BDefineCommon; }

  void setFatalWarnings(bool PEnable = true) { BFatalWarnings = PEnable; }

  bool isFatalWarnings() const { return BFatalWarnings; }

  void setWarningsAsErrors(bool PEnable = true) { BWarningsAsErrors = PEnable; }

  bool isWarningsAsErrors() const { return BWarningsAsErrors; }

  void setLTOOptRemarksFile(bool PEnable = false) {
    BLTOOptRemarksFile = PEnable;
  }

  bool hasLTOOptRemarksFile() const { return BLTOOptRemarksFile; }

  void setLTOOptRemarksDisplayHotness(std::string PSym) {
    if (!PSym.empty())
      BLTOOptRemarksDisplayHotness = true;
    else
      BLTOOptRemarksDisplayHotness = false;
  }

  bool hasLTOOptRemarksDisplayHotness() const {
    return BLTOOptRemarksDisplayHotness;
  }

  std::set<std::string> &getExcludeLTOFiles() { return ExcludeLTOFiles; }

  std::set<std::string> &getIncludeLTOFiles() { return IncludeLTOFiles; }

  StripSymbolMode getStripSymbolMode() const { return StripSymbols; }

  void setStripSymbols(StripSymbolMode PMode) { StripSymbols = PMode; }

  void setNoStdlib(bool PEnable = true) { BNoStdlib = PEnable; }

  bool nostdlib() const { return BNoStdlib; }

  void setShared() { HasShared = true; }

  bool hasShared() { return HasShared; }

  void setCref(bool PCref = true) { BCref = PCref; }

  void setNewDTags(bool PEnable = true) { BNewDTags = PEnable; }

  bool hasNewDTags() { return BNewDTags; }

  void setGCCref(std::string PSym) { GcCrefSym = PSym; }

  // LTO Functions, -flto --flto-options
  void setLTO(bool PLto = false) { Lto = PLto; }

  bool hasLTO() const { return Lto; }

  void setFatLTOObjects(bool V = true) { FatLTOObjects = V; }

  bool hasFatLTOObjects() const { return FatLTOObjects; }

  void setLTOOptions(llvm::StringRef OptionType);

  void addLTOCodeGenOptions(std::string O);

  void setSaveTemps(bool PSaveTemps) { Savetemps = PSaveTemps; }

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

  std::string copyFarCallsFromFile() const { return CopyFarCallsFromFile; }

  bool hasNoCopyFarCallsFromFile() const {
    return CopyFarCallsFromFile.empty();
  }

  /// No reuse of trampolines file.
  bool hasNoReuseOfTrampolinesFile() const {
    return NoReuseOfTrampolinesFile.empty();
  }

  std::string noReuseOfTrampolinesFile() const {
    return NoReuseOfTrampolinesFile;
  }

  void setNoReuseOfTrampolinesFile(std::string File) {
    NoReuseOfTrampolinesFile = File;
  }

  bool cref() { return BCref; }

  bool cref() const { return BCref; }

  CrefTableType &crefTable() { return CrefTable; }

  const CrefTableType &crefTable() const { return CrefTable; }

  const std::string &gcCref() const { return GcCrefSym; }

  // --use-move-veneer
  void setUseMovVeneer(bool PEnable = true) { BUseMovVeneer = PEnable; }

  bool getUseMovVeneer() const { return BUseMovVeneer; }

  // --pic-veneer
  void setPicVeneer(bool PEnable = true) { BPicVeneer = PEnable; }

  bool getPicVeneer() const { return BPicVeneer; }

  void setMergeEXIDXEntries(bool Merge) { MergeEXIDXEntries = Merge; }

  bool mergeEXIDXEntries() const { return MergeEXIDXEntries; }

  // -M, --print-map
  void setPrintMap(bool PEnable = true) { BPrintMap = PEnable; }

  bool printMap() const { return BPrintMap; }

  void setWarnMismatch(bool Enable) { WarnMismatch = Enable; }

  bool warnMismatch() const { return WarnMismatch; }

  // --gc-sections
  void setGCSections(bool PEnable = true) { BGCSections = PEnable; }

  bool gcSections() const { return BGCSections; }

  // --print-gc-sections
  void setPrintGCSections(bool PEnable = true) { BPrintGCSections = PEnable; }

  bool printGCSections() const { return BPrintGCSections; }

  void setICFMode(ICFMode Mode) { ICF = Mode; }
  bool icfEnabled() const { return ICF != ICFMode::None; }

  void setPrintICFSections(bool Enable = true) { BPrintICFSections = Enable; }
  bool printICFSections() const { return BPrintICFSections; }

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

  // --emit-link-stats
  void setLinkStatsReportFile(llvm::StringRef File) {
    LinkStatsReportFile = File.str();
  }

  const std::optional<std::string> &getLinkStatsReportFile() const {
    return LinkStatsReportFile;
  }

  // --ld-generated-unwind-info
  void setGenUnwindInfo(bool PEnable = true) { BGenUnwindInfo = PEnable; }

  bool genUnwindInfo() const { return BGenUnwindInfo; }

  // --Map <file>
  std::string layoutFile() const { return MapFile; }

  void setMapFile(std::string PMapFile) { MapFile = PMapFile; }

  // --TrampolineMap  <file>
  llvm::StringRef getTrampolineMapFile() const { return TrampolineMapFile; }

  void setTrampolineMapFile(llvm::StringRef M) { TrampolineMapFile = M; }

  // -G, max GP size option
  void setGPSize(int Gpsize) { GPSize = Gpsize; }

  int getGPSize() const { return GPSize; }

  // --force-dynamic
  void setForceDynamic() { BForceDynamic = true; }

  bool forceDynamic() const { return BForceDynamic; }

  // --dynamic-list
  void setDynamicList() { BDynamicList = true; }

  bool hasDynamicList() const { return BDynamicList; }

  void setAllowUndefinedVersion(bool Enable) { AllowUndefinedVersion = Enable; }

  bool allowUndefinedVersion() const { return AllowUndefinedVersion; }

  void setDefaultSymver() { BDefaultSymver = true; }

  bool hasDefaultSymver() const { return BDefaultSymver; }

  unsigned int getHashStyle() const { return HashStyle; }

  void setHashStyle(std::string HashStyleOption);

  // -----  link-in rpath  ----- //
  const RpathListType &getRpathList() const { return RpathList; }
  RpathListType &getRpathList() { return RpathList; }
  RpathRange rpaths() {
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
  UndefSymRange undefinedSymbols() {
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
  ExtListRange externSymbols() {
    return llvm::make_range(ExternList.begin(), ExternList.end());
  }

  DynListRange dynamicSymbols() {
    return llvm::make_range(DynList.begin(), DynList.end());
  }

  // -----  filter and auxiliary filter  ----- //
  void setFilter(const std::string &PFilter) { Filter = PFilter; }

  const std::string &filter() const { return Filter; }

  bool hasFilter() const { return !Filter.empty(); }

  // -----  exclude libs  ----- //
  ExcludeLIBSType &excludeLIBS() { return ExcludeLIBS; }

  bool isInExcludeLIBS(llvm::StringRef ResolvedPath,
                       llvm::StringRef NameSpecPath) const;

  // -- findPos --
  void setMergeStrings(bool MergeStrings) { BMergeStrings = MergeStrings; }

  bool mergeStrings() const { return BMergeStrings; }

  void setMergeConstants(bool MergeConstants) {
    BMergeConstants = MergeConstants;
  }

  bool getMergeConstants() const { return BMergeConstants; }

  void setLinkerVersionDirectiveEnabled(bool Enable = true) {
    EnableLinkerVersionDirective = Enable;
  }

  bool isLinkerVersionDirectiveEnabled() const {
    return EnableLinkerVersionDirective;
  }

  void setRecordCommandLine(bool Enable = true) { RecordCommandLine = Enable; }

  bool recordCommandLine() const { return RecordCommandLine; }

  void setEmitRelocs(bool EmitRelocs) {
    BEmitRelocs = EmitRelocs;
    ;
  }

  bool emitRelocs() const { return BEmitRelocs; }

  void setEmitGNUCompatRelocs(bool Value = true) {
    BEmitGNUCompatRelocs = Value;
  }

  bool emitGNUCompatRelocs() const { return BEmitGNUCompatRelocs; }

  // Align segments to a page boundary by default. Use --no-align-segments
  // to disable it.
  void setAlignSegments(bool Align = true) { BPageAlignSegments = Align; }

  bool alignSegmentsToPage() const { return BPageAlignSegments; }

  PreserveList &getPreserveList() { return PreserveCmdLine; }

  StringListConstRange codeGenOpts() const {
    return llvm::make_range(CodegenOpts.cbegin(), CodegenOpts.cend());
  }

  StringListConstRange asmOpts() const {
    return llvm::make_range(AsmOpts.cbegin(), AsmOpts.cend());
  }

  bool hasLTOAsmFile(void) const;

  StringListConstRange ltoAsmFile(void) const;

  void setLTOAsmFile(llvm::StringRef LtoAsmFile);

  bool hasLTOOutputFile(void) const;

  StringListConstRange ltoOutputFile(void) const;

  size_t ltoAsmFileSize() const { return LTOAsmFile.size(); }

  size_t ltoOutputFileSize() const { return LTOOutputFile.size(); }

  void setLTOOutputFile(llvm::StringRef LtoAsmFile);

  void setEmulation(std::string E) { Emulation = E; }

  llvm::StringRef getEmulation() const { return Emulation.c_str(); }

  void setLTOUseAs() { LTOUseAs = true; }

  bool ltoUseAssembler() const { return LTOUseAs; }

  void setLTOOptions(uint32_t LtoOption);

  bool rosegment() const { return Rosegment; }

  void setROSegment(bool R = false) { Rosegment = R; }

  SeparateSegmentKind getSeparateSegmentKind() const {
    return SeparateSegments;
  }

  void setSeparateSegmentKind(SeparateSegmentKind K) { SeparateSegments = K; }

  bool verifyLink() const { return Verify; }

  void setVerifyLink(bool V = true) { Verify = V; }

  void setMapFileWithColor(bool Color = false) { Colormap = Color; }

  bool colorMap() const { return Colormap; }

  void setInsertTimingStats(bool T) { InsertTimingStats = T; };

  bool getInsertTimingStats() const { return InsertTimingStats; }

  ErrorStyleType getErrorStyle() const;

  bool setErrorStyle(std::string ErrorStyle);

  bool useOldRuleMatching() const { return BUseOldRuleMatching; }

  void setUseOldRuleMatching(bool B) { BUseOldRuleMatching = B; }

  const SymbolRenameMap &renameMap() const { return SymbolRenames; }
  SymbolRenameMap &renameMap() { return SymbolRenames; }

  const AddressMapType &addressMap() const { return AddressMap; }
  AddressMapType &addressMap() { return AddressMap; }

  const AddressMapType &segmentAddressMap() const { return SegmentAddressMap; }
  AddressMapType &segmentAddressMap() { return SegmentAddressMap; }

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
  const std::optional<uint64_t> &imageBase() const { return ImageBase; }

  void setImageBase(uint64_t Value) { ImageBase = Value; }

  /// entry point
  const std::string &entry() const;

  void setEntry(const std::string &PEntry);

  bool hasEntry() const;

  llvm::ArrayRef<std::string> mapStyle() const { return MapStyles; }

  bool setMapStyle(llvm::StringRef MapStyle);

  void setArgs(std::vector<const char *> &Argv) { CommandLineArgs = Argv; }

  const std::vector<const char *> &args() const { return CommandLineArgs; }

  // Take the ownership of the provided argument list and return a non-owning
  // reference.
  llvm::opt::InputArgList &setParsedArgs(llvm::opt::InputArgList ArgList) {
    ParsedArgs = std::move(ArgList);
    return ParsedArgs;
  }

  llvm::opt::InputArgList &parsedArgs() { return ParsedArgs; }

  // --Threads
  void enableThreads() { EnableThreads = true; }

  void disableThreads() { EnableThreads = false; }

  bool threadsEnabled() const { return EnableThreads; }

  void setNumThreads(int N) { NumThreads = N; }

  int numThreads() const { return NumThreads; }

  // SymDef File.
  void setSymDef(bool Enable = true) { BSymDef = Enable; }

  bool symDef() const { return BSymDef; }

  void setAllowBSSMixing(bool Enable = true) { BAllowBSSMixing = Enable; }
  bool allowBssMixing() const { return BAllowBSSMixing; }

  void setAllowBSSConversion(bool Enable = true) {
    BAllowBSSConversion = Enable;
  }
  bool allowBssConversion() const { return BAllowBSSConversion; }

  void setSymDefFile(std::string S) {
    setSymDef();
    SymDefFile = S;
  }

  std::string symDefFile() const { return SymDefFile; }

  bool setSymDefFileStyle(llvm::StringRef S) {
    SymDefFileStyle = S;
    return (SymDefFileStyle.lower() == "provide" ||
            SymDefFileStyle.lower() == "default");
  }

  llvm::StringRef symDefFileStyle() const { return SymDefFileStyle; }

  bool fixCortexA53Erratum843419() const { return BFixCortexA53Errata843419; }

  void setFixCortexA53Errata843419(bool EnableErrata = true) {
    BFixCortexA53Errata843419 = EnableErrata;
  }

  void setBuildCRef() { BBuildCref = true; }

  bool buildCRef() const { return BBuildCref; }

  void setVerify(llvm::StringRef VerifyType);

  uint32_t verify() const { return DiagEngine->getPrinter()->verify(); }

  std::set<std::string> &verifyRelocList() { return RelocVerify; }

  // --------------------ROPI/RWPI Support -----------------------------
  bool hasRWPI() const { return BRWPI; }

  void setRWPI() { BRWPI = true; }

  bool hasROPI() const { return BROPI; }

  void setROPI() { BROPI = true; }

  enum class Target2Policy { Abs, Rel, GotRel };

  void setTarget2Policy(Target2Policy Value) { Target2 = Value; }

  Target2Policy getTarget2Policy() const { return Target2; }

  // --------------------AArch64 execute-only Support ------------------

  bool hasExecuteOnlySegments() { return BExecuteOnly; }
  void setExecuteOnlySegments() { BExecuteOnly = true; }

  // -------------------Unresolved Symbol Policy -----------------------
  bool setUnresolvedSymbolPolicy(llvm::StringRef O) {
    ReportUndefPolicy = O;
    return (O == "ignore-all" || O == "report-all" ||
            O == "ignore-in-object-files" || O == "ignore-in-shared-libs");
  }

  bool setOrphanHandlingMode(llvm::StringRef O) {
    MOrphanMode = llvm::StringSwitch<OrphanMode>(O)
                      .CaseLower("error", OrphanMode::Error)
                      .CaseLower("warn", OrphanMode::Warn)
                      .CaseLower("place", OrphanMode::Place)
                      .Default(OrphanMode::Invalid);

    if (MOrphanMode == OrphanMode::Invalid)
      return false;
    return true;
  }

  llvm::StringRef reportUndefPolicy() const { return ReportUndefPolicy; }
  OrphanMode getOrphanMode() const { return MOrphanMode; }

  // ------------------- ThinLTO Cache Support -------------------------
  bool isLTOCacheEnabled() const {
    return LTOOptions & LTOOptionType::LTOCacheEnabled;
  }
  llvm::StringRef getLTOCacheDirectory() const { return LTOCacheDirectory; }

  //--------------------Timing statistics--------------------------------
  // --print-stats
  bool printTimingStats(const char *TimeRegion = nullptr) const;

  void setPrintTimingStats() { BPrintTimeStats = true; }

  bool allUserPluginStatsRequested() const {
    return BPrintAllUserPluginTimeStats;
  }

  // --emit-stats <file>
  std::string timingStatsFile() const { return TimingStatsFile; }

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

  bool shouldDemangle() const { return BDemangle; }

  // -----------------Arch specific checking --------------------------
  bool validateArchOptions() const { return ValidateArchOpts; }

  void setValidateArchOptions() { ValidateArchOpts = true; }

  void setABIstring(llvm::StringRef ABIStr) { ABIString = ABIStr; }

  llvm::StringRef abiString() const { return ABIString; }

  // ----------------- Disable Guard ------------------------
  void setDisableGuardForWeakUndefs() { DisableGuardForWeakUndefs = true; }

  bool getDisableGuardForWeakUndefs() const {
    return DisableGuardForWeakUndefs;
  }

  void setRISCVRelax(bool Value = true) { BRiscvRelax = Value; }

  bool getRISCVRelax() const { return BRiscvRelax; }

  void setRelax(bool Value) { ShouldRelax = Value; }

  bool getRelax() const { return ShouldRelax; }

  void setRISCVZeroRelax(bool Relax) { RiscvZeroRelax = Relax; }

  bool getRISCVZeroRelax() const { return RiscvZeroRelax; }

  void setRISCVGPRelax(bool Relax) { RiscvGPRelax = Relax; }

  bool getRISCVGPRelax() const { return RiscvGPRelax; }

  void setRISCVRelaxToC(bool Value = true) { BRiscvRelaxToC = Value; }

  bool getRISCVRelaxToC() const { return BRiscvRelaxToC; }

  void setRISCVRelaxXqci(bool Value) { BRiscvRelaxXqci = Value; }

  bool getRISCVRelaxXqci() const { return BRiscvRelaxXqci; }

  void setRISCVRelaxTLSDESC(bool Value) { BRiscvRelaxTLSDESC = Value; }

  bool getRISCVRelaxTLSDESC() const { return BRiscvRelaxTLSDESC; }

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

  void setRISCVRelaxGOT(bool Value) { BRiscvRelaxGOT = Value; }

  bool getRISCVRelaxGOT() const { return BRiscvRelaxGOT; }

  bool warnCommon() const { return BWarnCommon; }

  void setWarnCommon() { BWarnCommon = true; }

  void setAllowIncompatibleSectionsMix(bool F) {
    AllowIncompatibleSectionsMix = F;
  }

  bool allowIncompatibleSectionsMix() const {
    return AllowIncompatibleSectionsMix;
  }

  void setShowProgressBar() { ProgressBar = true; }

  bool showProgressBar() const { return ProgressBar; }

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

  bool displaySummary() { return DisplaySummary; }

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
  bool hasDynamicLinker() const { return BDynamicLinker; }

  void setHasDynamicLinker(bool Val) { BDynamicLinker = Val; }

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
  void enableRelaxation() { BRelaxation = true; }

  bool isLinkerRelaxationEnabled() const { return BRelaxation; }

  void setFatalInternalErrors(bool PEnable) { FatalInternalErrors = PEnable; }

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

  // The return value indicates m_MapStyle modification
  bool checkAndUpdateMapStyleForPrintMap();

  void enableGlobalStringMerge() { GlobalMergeNonAllocStrings = true; }

  bool shouldGlobalStringMerge() const { return GlobalMergeNonAllocStrings; }

  // --keep-labels
  void setKeepLabels() { BKeepLabels = true; }

  bool shouldKeepLabels() const { return BKeepLabels; }

  // --check-sections
  void setEnableCheckSectionOverlaps() { BEnableOverlapChecks = true; }

  // --no-check-sections
  void setDisableCheckSectionOverlaps() { BEnableOverlapChecks = false; }

  bool doCheckOverlaps() const { return BEnableOverlapChecks; }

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

  bool setSortCommon(llvm::StringRef value) {
    if (value.lower() == "ascending") {
      SortCommon = SortCommonSymbols::AscendingAlignment;
      return true;
    }
    if (value.lower() == "descending") {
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
  bool setSortSection(llvm::StringRef value) {
    if (value.lower() == "alignment") {
      SortSection = SortSection::Alignment;
      return true;
    }
    if (value.lower() == "name") {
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
  bool shouldPrintMemoryUsage() const { return BPrintMemoryUsage; }

  void setShowPrintMemoryUsage(bool ShowUsage) {
    BPrintMemoryUsage = ShowUsage;
  }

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
  bool useDefaultPlugins() const { return UseDefaultPlugins; }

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
  bool BCombReloc = true;               // combreloc, nocombreloc
  bool BGlobal = false;                 // z,global
  bool BInitFirst = false;              // initfirst
  bool BNoCopyReloc = false;            // nocopyreloc
  bool BRelro = false;                  // relro, norelro
  bool BNow = false;                    // lazy, now
  bool Bsymbolic = false;               // --Bsymbolic
  bool TextRelocsAllowed = false;       // --z notext
  bool BsymbolicFunctions = false;      // --Bsymbolic-functions
  bool Bgroup = false;
  bool BPIE = false;
  bool BColor = true;             // --color[=true,false,auto]
  bool BCreateEhFrameHdr = false; // --eh-frame-hdr
  bool BCreateEhFrameHdrSet = false;
  bool BCreateSFrameHdr = false;  // --sframe-hdr
  bool BOMagic = false;            // -N, --omagic
  bool BNMagic = false;            // -n, --nmagic
  bool BStripDebug = false;        // -S, --strip-debug
  bool BExportDynamic = false;     //-E, --export-dynamic
  bool BWarnSharedTextrel = false; // --warn-shared-textrel
  bool BWarnRWXSegments = true;    // --no-warn-rwx-segments
  bool BWarnCommon = false;        // --warn-common
  bool BDefineCommon = false;      // -d, -dc, -dp
  bool BFatalWarnings = false;     // --fatal-warnings
  bool BWarningsAsErrors = false;  // -Werror
  bool BLTOOptRemarksFile = false; // --opt-record-file
  bool BLTOOptRemarksDisplayHotness = false; // --display-hotness-remarks
  bool BNoStdlib = false;                    // -nostdlib
  bool BPrintMap = false;                    // --print-map
  bool WarnMismatch = true;                  // --[no-]warn-mismatch
  bool BUseOldRuleMatching = false;          // --use-old-rule-matching
  bool BGCSections = false;          // --gc-sections
  bool BPrintGCSections = false;     // --print-gc-sections
  ICFMode ICF = ICFMode::None;       // --icf
  bool BPrintICFSections = false;    // --print-icf-sections
  bool BGenUnwindInfo = true;        // --ld-generated-unwind-info
  bool BForceDynamic = false;        // --force-dynamic
  bool BDynamicList = false;         // --dynamic-list flag
  bool AllowUndefinedVersion = true; // --[no-]undefined-version
  bool BDefaultSymver = false;       // --default-symver
  bool BHasDyld = false;             // user set dynamic linker ?
  bool NoInhibitExec = false;        //--noinhibit-exec
  bool NoGnuStack = false;           //--nognustack
  bool BNoTrampolines = false;       //--no-trampolines
  bool BMergeStrings = true;         //--merge-strings
  bool BMergeConstants = true;       //--merge-constants
  bool BEmitRelocs = false;          //--emit-relocs
  bool BEmitGNUCompatRelocs = false; // --emit-gnu-compat-relocs
  bool BCref = false;                // --cref
  bool BBuildCref = false;           // noflag, buildCRef
  bool BUseMovVeneer = false;        // --use-mov-veneer
  bool BPicVeneer = false;           // --pic-veneer
  bool MergeEXIDXEntries = true;     // --[no-]merge-exidx-entries
  bool BNoDelete = false;            // -z nodelete
  bool BNewDTags = false;            //--enable(disable)-new-dtags
  bool BWarnOnce = false;            // --warn-once
  bool BForceBTI = false;            // -z force-bti
  bool BForcePACPLT = false;         // -z pac-plt
  uint32_t GPSize = 8;               // -G, --gpsize
  bool Lto = false;
  bool FatLTOObjects = false;                    // --fat-lto-objects
  bool LTOUseAs = false;                         // --flto-use-as
  StripSymbolMode StripSymbols = KeepAllSymbols; // Strip symbols ?
  bool BPageAlignSegments = true;   // Does the linker need to align segments to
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
  bool BSymDef = false;            // --symdef
  std::string SymDefFile;          // --symdef-file
  llvm::StringRef SymDefFileStyle; // --symdef-style
  bool BAllowBSSMixing = false;    // --disable-bss-mixing
  bool BAllowBSSConversion = false;       // --disable-bss-conversion
  bool BFixCortexA53Errata843419 = false; // --fix-cortex-a53-843419
  bool BRWPI = false;                     // --frwpi
  bool BROPI = false;                     // --fropi
  Target2Policy Target2 = Target2Policy::GotRel; // --target2
  bool BExecuteOnly = false;              // --execute-only
  bool BPrintTimeStats = false;           // --print-stats
  bool BPrintAllUserPluginTimeStats = false;
  bool BDemangle = true;                  // --demangle-style
  bool ValidateArchOpts = false;          // check -mabi with backend
  bool DisableGuardForWeakUndefs = false; // hexagon specific option to
                                          // disable guard functionality.
  bool BRiscvRelax = true;                // enable riscv relaxation
  bool ShouldRelax = false; // x86-64 GOTPCRELX relaxation (opt-in via --relax)
  bool RiscvZeroRelax = true;             // Zero-page relaxation
  bool RiscvGPRelax = true;               // GP relaxation
  bool BRiscvRelaxToC = true; // enable riscv relax to compressed code
  bool BRiscvRelaxXqci = false; // enable riscv relaxations for xqci
  bool BRiscvRelaxTLSDESC = true; // enable riscv relaxations for TLSDESC
  RISCVRelaxTbljalMode RiscvRelaxTbljal =
      RISCVRelaxTbljalMode::None; // enable Zcmt/Xqccmt table jump relaxation
  bool BRiscvRelaxGOT = true;     // enable RISC-V GOT load relaxations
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
  std::optional<std::string>
      LinkStatsReportFile;               // --emit-link-stats output path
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
  OrphanMode MOrphanMode = OrphanMode::Place;
  std::string LTOCacheDirectory = "";
  std::vector<std::string> PluginConfig;
  llvm::StringRef ABIString = "";
  llvm::StringRef TrampolineMapFile; // TrampolineMap
  bool SymbolTracingRequested = false;
  bool SectionTracingRequested = false;
  bool PluginTracingRequested = false;
  std::vector<llvm::StringRef> RequestedTimeRegions;
  DiagnosticEngine *DiagEngine = nullptr;
  bool BDynamicLinker = true;
  std::string DefaultMapStyle = "txt";
  bool EmitUniqueOutputSections = false; // --unique-output-sections
  bool BRelaxation = false;              // --relaxation
  llvm::SmallVector<std::string, 8> MapStyles;
  bool GlobalMergeNonAllocStrings = false; // --global-merge-non-alloc-strings
  bool BKeepLabels = false;                // --keep-labels (RISC-V)
  bool BEnableOverlapChecks = true; // --check-sections/--no-check-sections
  bool ThinArchiveRuleMatchingCompat = false;
  bool BPrintMemoryUsage = false;              // --print-memory-usage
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
