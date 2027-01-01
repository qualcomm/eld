//===- GnuLdDriver.cpp-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Driver/GnuLdDriver.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Input/InputAction.h"
#if defined(ELD_ENABLE_TARGET_ARM) || defined(ELD_ENABLE_TARGET_AARCH64)
#include "eld/Driver/ARMLinkDriver.h"
#endif
#ifdef ELD_ENABLE_TARGET_HEXAGON
#include "eld/Driver/HexagonLinkDriver.h"
#endif
#ifdef ELD_ENABLE_TARGET_RISCV
#include "eld/Driver/RISCVLinkDriver.h"
#endif
#ifdef ELD_ENABLE_TARGET_TEMPLATE
#include "eld/Driver/TemplateLinkDriver.h"
#endif
#ifdef ELD_ENABLE_TARGET_X86
#include "eld/Driver/x86_32LinkDriver.h"
#include "eld/Driver/x86_64LinkDriver.h"
#endif
#include "eld/Config/LinkerConfig.h"
#include "eld/Input/JustSymbolsAction.h"
#include "eld/Input/ZOption.h"
#include "eld/LayoutMap/TextLayoutPrinter.h"
#include "eld/LayoutMap/YamlLayoutPrinter.h"
#include "eld/Object/ArchiveMemberReport.h"
#include "eld/Script/Plugin.h"
#include "eld/Support/FileSystem.h"
#include "eld/Support/MappingFileReader.h"
#include "eld/Support/MsgHandling.h"
#include "eld/Support/OutputTarWriter.h"
#include "eld/Support/Path.h"
#include "eld/Support/StringUtils.h"
#include "eld/Support/TargetRegistry.h"
#include "eld/Support/TargetSelect.h"
#include "eld/Support/Utils.h"
#include "eld/Target/TargetMachine.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/LTO/LTO.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Object/ELF.h"
#include "llvm/Remarks/HotnessThresholdParser.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include <optional>
#include <thread>

using namespace llvm;
using namespace llvm::opt;
using namespace eld;

#define OPTTABLE_CODE
#include "eld/Driver/GnuLinkerOptions.inc"

OPT_GnuLdOptTable::OPT_GnuLdOptTable() : OptTable(optionTables()) {}

GnuLdDriver::GnuLdDriver(LinkerConfig &C, DriverFlavor F)
    : Config(C), DiagEngine(C.getDiagEngine()), DriverScript(Config),
      SelectedFlavor(F) {}

GnuLdDriver::~GnuLdDriver() {
  if (SignalDriver == this)
    SignalDriver = nullptr;
}

GnuLdDriver *GnuLdDriver::Create(LinkerConfig &C, uint8_t Machine,
                                 bool Is64bit) {
  switch (Machine) {
#ifdef ELD_ENABLE_TARGET_HEXAGON
  case llvm::ELF::EM_HEXAGON:
    return HexagonLinkDriver::Create(C, Is64bit);
#endif
#if defined(ELD_ENABLE_TARGET_ARM) || defined(ELD_ENABLE_TARGET_AARCH64)
  case llvm::ELF::EM_ARM:
  case llvm::ELF::EM_AARCH64:
    return ARMLinkDriver::Create(C, Is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_RISCV
  case llvm::ELF::EM_RISCV:
    return RISCVLinkDriver::Create(C, Is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_TEMPLATE
    // case llvm::ELF::EM_TEMPLATE:
    // return TemplateLinkDriver::Create(C, is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_X86
  case llvm::ELF::EM_X86_64:
    return x86_64LinkDriver::Create(C, Is64bit);
  case llvm::ELF::EM_386:
    return x86_32LinkDriver::Create(C, Is64bit);
#endif
  default:
    break;
  }
  return nullptr;
}

GnuLdDriver *GnuLdDriver::Create(LinkerConfig &C, DriverFlavor F,
                                 std::string InferredArch) {
  switch (F) {
#ifdef ELD_ENABLE_TARGET_HEXAGON
  case DriverFlavor::Hexagon:
    return HexagonLinkDriver::Create(C, InferredArch);
#endif
#if defined(ELD_ENABLE_TARGET_ARM) || defined(ELD_ENABLE_TARGET_AARCH64)
  case DriverFlavor::ARM_AArch64:
    return ARMLinkDriver::Create(C, InferredArch);
#endif
#ifdef ELD_ENABLE_TARGET_RISCV
  case DriverFlavor::RISCV32_RISCV64:
    return RISCVLinkDriver::Create(C, InferredArch);
#endif
#ifdef ELD_ENABLE_TARGET_TEMPLATE
  case DriverFlavor::Template:
    return TemplateLinkDriver::Create(C, InferredArch);
#endif
#ifdef ELD_ENABLE_TARGET_X86
  case DriverFlavor::x86_64:
    return x86_64LinkDriver::Create(C, InferredArch);
  case DriverFlavor::x86_32:
    return x86_32LinkDriver::Create(C, InferredArch);
#endif
  default:
    return eld::make<GnuLdDriver>(C, F);
  }
  return nullptr;
}

bool GnuLdDriver::emitStats(eld::Module &M) const {
  std::string File = Config.getOptions().getTimingStatsFile();
  std::error_code error;
  llvm::raw_fd_ostream *StatsFile = nullptr;
  if (!File.empty()) {
    StatsFile = new llvm::raw_fd_ostream(File, error, llvm::sys::fs::OF_None);
    if (error) {
      Config.raise(Diag::fatal_unwritable_output) << File << error.message();
      return false;
    }
  }
  llvm::raw_fd_ostream *OutStream = &llvm::outs();
  if (StatsFile)
    OutStream = StatsFile;
  llvm::TimerGroup::printAll(*OutStream);
  llvm::TimerGroup::clearAll();
  M.getLinkerScript().printPluginTimers(*OutStream);
  delete StatsFile;
  return true;
}

bool GnuLdDriver::checkAndRaiseTraceDiagEntry(eld::Expected<void> E) const {
  if (E)
    return true;
  Config.getDiagEngine()->raiseDiagEntry(std::move(E.error()));
  return false;
}

const char *GnuLdDriver::getLtoStatus() const { return "Enabled"; }

void GnuLdDriver::printAboutInfo() const {
  outs() << "Supported Targets: ";
  for (const auto &x : SupportedTargets)
    outs() << x << " ";
  outs() << "\n";
  if (!eld::getVendorName().empty()) {
    outs() << "Linker from " << eld::getVendorName() << " Version "
           << eld::getVendorVersion() << "\n";
  }
  outs() << "Linker based on LLVM version: " << eld::getELDVersion() << "\n";
  outs() << "Linker Plugin Support Enabled\n";
  outs() << "Linker Plugin Interface Version "
         << LINKER_PLUGIN_API_MAJOR_VERSION << "."
         << LINKER_PLUGIN_API_MINOR_VERSION << "\n";
  outs() << "LTO Support " << getLtoStatus() << "\n";
}

void GnuLdDriver::printVersionInfo() const {
  // The first line's first two words are deliberately "GNU"/"ld", ending in
  // nothing but the bare version number. Build systems that identify the
  // linker by parsing --version output (e.g. the Linux kernel's
  // scripts/ld-version.sh) look for a first line whose first two words are
  // exactly "GNU"/"ld" and take the last word on that line as the version;
  // without this, such scripts reject eld as an "unknown linker".
  outs() << "GNU ld compatible linker - eld " << eld::getELDVersion() << "\n";
  outs() << "Supported Targets: ";
  for (const auto &x : SupportedTargets)
    outs() << x << " ";
  outs() << "\n";
}

// Some command line options or some combinations of them are not allowed.
// This function checks for such errors.
template <class T>
bool GnuLdDriver::checkOptions(llvm::opt::InputArgList &Args) const {
  // TODO: Disabled since this will get replaced with a warning.
  // check --thread-count and if threads are disabled.
  // if (Args.getLastArg(T::thread_count)) {
  //   if (!Config.options().threadsEnabled()) {
  //     Config.raise(Diag::thread_count_with_no_threads);
  //     return false;
  //   }
  // }
  return true;
}

int GnuLdDriver::getInteger(llvm::opt::InputArgList &Args, unsigned Key,
                            int Default) const {
  int V = Default;
  if (auto *Arg = Args.getLastArg(Key)) {
    if (Arg->getNumValues()) {
      StringRef S = Arg->getValue();
      S.getAsInteger(10, V);
    }
  }
  return V;
}

uint32_t GnuLdDriver::getUnsignedInteger(llvm::opt::Arg *Arg,
                                         uint32_t Default) const {
  uint32_t V = Default;
  if (!Arg || !Arg->getNumValues())
    return V;
  StringRef S = Arg->getValue();
  // getAsInteger returns true to signify the error
  // The string is considered erroneous if empty or if it overflows the type
  // of V.
  if (S.getAsInteger(10, V)) {
    Config.raise(Diag::invalid_value_for_option)
        << Arg->getOption().getPrefixedName() << S;
    V = Default;
  }
  return V;
}

template <class T>
void GnuLdDriver::processSearchDirectories(llvm::opt::InputArgList &Args) {
  if (const auto *Arg = Args.getLastArg(T::sysroot))
    Config.setSysRoot(Arg->getValue());

  std::vector<std::string> SearchDirs;
  for (const auto *Arg : Args.filtered(T::L)) {
    if (!Config.getSearchDirs().insert(Arg->getValue()))
      Config.raise(Diag::cannot_open_search_dir) << Arg->getValue();
    SearchDirs.push_back(Arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::L), SearchDirs);

  llvm::SmallString<128> CurrentPath;
  llvm::sys::fs::current_path(CurrentPath);
  Config.getSearchDirs().insert(std::string(CurrentPath));
}

template <class T>
void GnuLdDriver::processPluginOptions(llvm::opt::InputArgList &Args) {
  for (const auto *Arg : Args.filtered(T::plugin_config))
    Config.getOptions().addPluginConfig(Arg->getValue());
  if (Args.hasArg(T::noDefaultPlugins))
    Config.getOptions().setNoDefaultPlugins();
}

template <class T>
bool GnuLdDriver::processOptions(llvm::opt::InputArgList &Args) {
  // --color=mode
  bool res = Driver::shouldColorize();

  if (llvm::opt::Arg *arg = Args.getLastArg(T::color)) {
    res = llvm::StringSwitch<bool>(arg->getValue())
              .Case("never", false)
              .Case("always", true)
              .Case("auto", res)
              .Default(false);
  }
  Config.getOptions().setColor(res);
  Config.getPrinter()->setUseColor(res);

  // --error-limit
  if (llvm::opt::Arg *arg = Args.getLastArg(T::error_limit))
    Config.getPrinter()->setUserErrorLimit(getUnsignedInteger(arg, 10));

  // --warn-limit
  if (llvm::opt::Arg *arg = Args.getLastArg(T::warn_limit))
    Config.getPrinter()->setUserWarningLimit(getUnsignedInteger(arg, 10));

  // Accept numeric -O levels for GNU linker compatibility, but ignore them.
  for (auto *Arg : Args.filtered(T::O))
    getUnsignedInteger(Arg, 0);

  // -t
  if (Args.hasArg(T::dash_t))
    Config.getOptions().setTrace(true);

  // --trace
  for (auto *arg : Args.filtered(T::trace))
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace(arg->getValue()));

  // --trace-symbol, -y
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_symbol)) {
    std::string symbolName = std::string(arg->getValue());
    std::string trace = "symbol=" + symbolName;
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace(trace.c_str()));
  }

  // --trace-reloc
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_reloc)) {
    std::string symbolName = std::string(arg->getValue());
    std::string trace = "reloc=" + symbolName;
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace(trace.c_str()));
  }

  // --trace-lto
  if (Args.hasArg(T::trace_lto)) {
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace("lto"));
    Config.addCommandLine(Table->getOptionName(T::trace_lto), true);
  }

  // --trace-merge-strings
  for (llvm::opt::Arg *Arg : Args.filtered(T::trace_merge_strings)) {
    std::string Args = Arg->getValue();
    std::string Trace = "merge-strings=" + Args;
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace(Trace.c_str()));
  }

  // --trace-section
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_section)) {
    auto sectionName = std::string(arg->getValue());
    auto trace = "section=" + sectionName;
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace(trace.c_str()));
  }

  // --relocation-options
  for (auto *arg : Args.filtered(T::verify_options))
    Config.getOptions().setVerify(arg->getValue());

  // -soname
  if (llvm::opt::Arg *arg = Args.getLastArg(T::soname)) {
    Config.getOptions().setSOName(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::soname), arg->getValue());
  }

  // -rpath
  for (auto *arg : Args.filtered(T::rpath))
    Config.getOptions().getRpathList().push_back(arg->getValue());

  // --script, -T
  if (Args.hasArg(T::T)) {
    // Dont align segments if a linker script is passed.
    Config.getOptions().setAlignSegments(false);
    Config.addCommandLine(Table->getOptionName(T::T), true);
  }

  // --just-symbols, -R
  if (Args.hasArg(T::R))
    Config.addCommandLine(Table->getOptionName(T::R), true);

  for (auto *arg : Args.filtered(T::u))
    Config.getOptions().getUndefSymList().emplace_back(
        eld::make<StrToken>(arg->getValue()));

  // --verbose
  if (Args.hasArg(T::verbose))
    Config.getOptions().setVerbose();

  // --verbose=0,1,2,...
  if (llvm::opt::Arg *arg = Args.getLastArg(T::verbose_level)) {
    llvm::StringRef value = arg->getValue();
    uint32_t verboseLevel = 0;
    if (value.getAsInteger(0, verboseLevel)) {
      Config.raise(Diag::invalid_value_for_option)
          << arg->getOption().getPrefixedName() << arg->getValue();
      return false;
    }
    // Just to be GNU compatible.
    if (verboseLevel > 2) {
      Config.raise(Diag::invalid_value_for_option)
          << arg->getOption().getPrefixedName() << arg->getValue();
      return false;
    }
    Config.getOptions().setVerbose(verboseLevel);
  }

  // --chroot
  if (llvm::opt::Arg *arg = Args.getLastArg(T::chroot))
    Config.setChroot(arg->getValue());

  // --[no-]fatal-warnings
  Config.getOptions().setFatalWarnings(
      Args.hasFlag(T::fatal_warnings, T::no_fatal_warnings, /*default=*/false));

  // --opt-record-file
  if (Args.hasArg(T::opt_record_file)) {
    Config.getOptions().setLTOOptRemarksFile(true);
    Config.addCommandLine(Table->getOptionName(T::opt_record_file), true);
  }

  // --display-hotness
  std::vector<std::string> remarks;
  for (auto *arg : Args.filtered(T::display_hotness)) {
    Config.getOptions().setLTOOptRemarksDisplayHotness(arg->getValue());
    remarks.push_back(arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::display_hotness), remarks);

  processSearchDirectories<T>(Args);
  processPluginOptions<T>(Args);

  // -pie
  Config.getOptions().setPIE(Args.hasFlag(T::pie, T::no_pie, false));

  // --relax/--no-relax: enable/disable relaxations (disabled by default)
  Config.getOptions().setRelax(
      Args.hasFlag(T::relax, T::no_relax, /*default=*/false));

  // --emit-stats
  if (llvm::opt::Arg *arg = Args.getLastArg(T::emit_timing_stats)) {
    Config.getOptions().setPrintTimingStats();
    Config.getOptions().setTimingStatsFile(arg->getValue());
  }

  // --time-region
  if (llvm::opt::Arg *arg = Args.getLastArg(T::time_region)) {
    Config.getOptions().setPrintTimingStats();
    if (!Config.getOptions().setRequestedTimingRegions(arg->getValue())) {
      Config.raise(Diag::invalid_value_for_option)
          << arg->getOption().getPrefixedName() << arg->getValue();
      return false;
    }
  }

  if (Args.hasArg(T::print_timing_stats))
    Config.getOptions().setPrintTimingStats();

  // -Bsymbolic
  Config.getOptions().setBsymbolic(Args.hasArg(T::Bsymbolic));

  // -Bsymbolic-functions
  if (Args.hasArg(T::Bsymbolic_functions))
    Config.getOptions().setBsymbolicFunctions(true);

  // -Bgroup
  Config.getOptions().setBgroup(Args.hasArg(T::Bgroup));

  // --dynamic-linker
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dynamic_linker))
    Config.getOptions().setDyld(arg->getValue());

  // -init
  if (llvm::opt::Arg *arg = Args.getLastArg(T::init))
    Config.getOptions().setDtInit(arg->getValue());

  // -fini
  if (llvm::opt::Arg *arg = Args.getLastArg(T::fini))
    Config.getOptions().setDtFini(arg->getValue());

  // --allow-multiple-definition
  Config.getOptions().setMulDefs(Args.hasArg(T::allow_multiple_definition));

  // --warn-once
  Config.getOptions().setWarnOnce(Args.hasArg(T::warn_once));

  // --noinhibit-exec
  Config.getOptions().setNoInhibitExec(Args.hasArg(T::noinhibit_exec));

  // --eh-frame-hdr
  if (Args.hasArg(T::eh_frame_hdr))
    Config.getOptions().setEhFrameHdr(true);

  // --sframe-hdr
  if (Args.hasArg(T::sframe_hdr))
    Config.getOptions().setSFrameHdr(true);

  // -s, --strip-debug
  bool hasStripDebug = Args.hasArg(T::strip_debug) || Args.hasArg(T::strip_all);
  Config.getOptions().setStripDebug(hasStripDebug);
  Config.addCommandLine(Table->getOptionName(T::strip_debug), hasStripDebug);

  // --discard-all
  if (Args.hasArg(T::discard_all))
    Config.getOptions().setStripSymbols(eld::GeneralOptions::StripLocals);
  else {
    // --strip-all
    if (Args.hasArg(T::strip_all)) {
      Config.getOptions().setStripSymbols(eld::GeneralOptions::StripAllSymbols);
      Config.addCommandLine(Table->getOptionName(T::strip_all), true);
    } else {
      // --discard-locals
      if (Args.hasArg(T::discard_locals))
        Config.getOptions().setStripSymbols(
            eld::GeneralOptions::StripTemporaries);
    }
  }

  // --[no-]export-dynamic, -E
  Config.getOptions().setExportDynamic(
      Args.hasFlag(T::export_dynamic, T::no_export_dynamic, /*default=*/false));

  // --export-dynamic-symbol
  for (auto *Arg : Args.filtered(T::export_dynamic_symbol))
    Config.getOptions().getExportDynSymList().emplace_back(
        eld::make<StrToken>(Arg->getValue()));

  // -d, -dc
  Config.getOptions().setDefineCommon(Args.hasArg(T::d));

  // -nostdlib
  Config.getOptions().setNoStdlib(Args.hasArg(T::nostdlib));

  // -M
  if (Args.hasArg(T::MapText))
    Config.getOptions().setPrintMap(true);

  // --hash-style
  if (llvm::opt::Arg *arg = Args.getLastArg(T::hash_style)) {
    Config.getOptions().setHashStyle(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::hash_style), arg->getValue());
  }

  // -Map
  if (llvm::opt::Arg *arg = Args.getLastArg(T::Map)) {
    Config.getOptions().setMapFile(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::Map), arg->getValue());
  }

  // -TrampolineMap
  if (llvm::opt::Arg *arg = Args.getLastArg(T::TrampolineMap)) {
    Config.getOptions().setTrampolineMapFile(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::TrampolineMap),
                          arg->getValue());
  }

  // --flto-use-as
  if (Args.hasArg(T::flto_use_as)) {
    Config.getOptions().setLTOUseAs();
    Config.addCommandLine(Table->getOptionName(T::flto_use_as), true);
  }

  // -color-map
  Config.getOptions().setMapFileWithColor(Args.hasArg(T::color_map));

  // If -M option is used, lets try to use color.
  Config.getOptions().setMapFileWithColor(Args.hasArg(T::PrintMap));

  // --MapDetail
  for (llvm::opt::Arg *arg : Args.filtered(T::MapDetail)) {
    eld::Expected<void> E = eld::LayoutInfo::setLayoutDetail(
        arg->getValue(), Config.getDiagEngine());
    if (!E) {
      Config.raiseDiagEntry(std::move(E.error()));
      return false;
    }
  }

  // -MapStyle
  for (auto *style : Args.filtered(T::MapStyle)) {
    // Record commandline in binary map
    Config.addCommandLine(Table->getOptionName(T::MapStyle), style->getValue());
    if (!Config.getOptions().setMapStyle(style->getValue())) {
      Config.raise(Diag::invalid_option_mapstyle);
      return false;
    }
  }

  // --cref
  if (Args.getLastArg(T::cref))
    Config.getOptions().setCref();

  // --gc-cref
  if (llvm::opt::Arg *arg = Args.getLastArg(T::gc_cref)) {
    Config.getOptions().setGCCref(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::gc_cref), arg->getValue());
  }

  // --rosegment
  if (!Config.getOptions().getRosegment())
    Config.getOptions().setROSegment(Args.hasArg(T::rosegment));

  // --emit-timing-stats-in-output
  if (Args.hasArg(T::emit_timing_stats_in_output))
    Config.getOptions().setInsertTimingStats(true);

  // --error-style=[gnu|llvm]
  if (llvm::opt::Arg *arg = Args.getLastArg(T::error_style)) {
    if (!Config.getOptions().setErrorStyle(arg->getValue())) {
      Config.raise(Diag::invalid_option_error_style);
      return false;
    }
  }

  // --[no-]warn-shared-textrel
  Config.getOptions().setWarnSharedTextrel(Args.hasFlag(
      T::warn_shared_textrel, T::no_warn_shared_textrel, /*default=*/false));

  // --[no-]warn-rwx-segments
  Config.getOptions().setWarnRWXSegments(Args.hasFlag(
      T::warn_rwx_segments, T::no_warn_rwx_segments, /*default=*/true));

  // --warn-common
  if (Args.hasArg(T::warn_common))
    Config.getOptions().setWarnCommon();

  // --enable-new-dtags, --disable-new-dtags
  bool newdtags =
      Args.hasFlag(T::enable_newdtags, T::disable_newdtags, /*default=*/false);
  Config.getOptions().setNewDTags(newdtags);

  // --enable-linker-version / --disable-linker-version
  bool linkerVersion = Args.hasFlag(
      T::enable_linker_version, T::disable_linker_version, /*default=*/false);
  Config.getOptions().setLinkerVersionDirectiveEnabled(linkerVersion);
  if (linkerVersion)
    Config.addCommandLine(Table->getOptionName(T::enable_linker_version), true);
  else
    Config.addCommandLine(Table->getOptionName(T::disable_linker_version),
                          true);

  bool recordCommandLine = Args.hasFlag(
      T::record_command_line, T::no_record_command_line, /*default=*/false);
  Config.getOptions().setRecordCommandLine(recordCommandLine);

  // --[no-]emit-relocs, --emit-relocs-llvm
  if (llvm::opt::Arg *arg = Args.getLastArg(T::emit_relocs, T::no_emit_relocs,
                                            T::emit_relocs_llvm)) {
    bool emitRelocs = false;
    switch (arg->getOption().getID()) {
    case T::emit_relocs_llvm: {
      emitRelocs = true;
      break;
    }
    case T::emit_relocs: {
      emitRelocs = true;
      Config.getOptions().setEmitGNUCompatRelocs(true);
      Config.addCommandLine(Table->getOptionName(T::emit_relocs), true);
      break;
    }
    case T::no_emit_relocs: {
      emitRelocs = false;
      Config.getOptions().setEmitGNUCompatRelocs(false);
      break;
    }
    default:
      break;
    }
    Config.getOptions().setEmitRelocs(emitRelocs);
  }

  // --compress-debug-sections={none,zlib,zstd}
  if (llvm::opt::Arg *arg = Args.getLastArg(T::compress_debug_sections)) {
    llvm::StringRef value = arg->getValue();
    llvm::DebugCompressionType type = llvm::DebugCompressionType::None;
    if (value == "zlib")
      type = llvm::DebugCompressionType::Zlib;
    else if (value == "zstd")
      type = llvm::DebugCompressionType::Zstd;
    else if (value != "none") {
      Config.raise(Diag::invalid_value_for_option)
          << "--compress-debug-sections" << value;
      return false;
    }
    if (type != llvm::DebugCompressionType::None &&
        llvm::compression::getReasonIfUnsupported(
            llvm::compression::formatFor(type))) {
      Config.raise(Diag::zlib_not_available);
      return false;
    }
    Config.getOptions().setCompressDebugSections(type);
    Config.addCommandLine(Table->getOptionName(T::compress_debug_sections),
                          value);
  }

  // --no-merge-strings
  Config.getOptions().setMergeStrings(!Args.hasArg(T::no_merge_strings));
  Config.addCommandLine(Table->getOptionName(T::no_merge_strings),
                        Args.hasArg(T::no_merge_strings));

  // --no-merge-constants
  Config.getOptions().setMergeConstants(!Args.hasArg(T::no_merge_constants));
  Config.addCommandLine(Table->getOptionName(T::no_merge_constants),
                        Args.hasArg(T::no_merge_constants));

  // --[no-]warn-mismatch
  // This flag defaults to none so only set it if at least one of the two flags
  // are present.
  if (Args.hasArg(T::warn_mismatch) || Args.hasArg(T::no_warn_mismatch)) {
    Config.getOptions().setWarnMismatch(
        Args.hasFlag(T::warn_mismatch, T::no_warn_mismatch, /*default=*/true));
  }

  // --no-trampolines
  if (Args.hasArg(T::no_trampolines)) {
    Config.getOptions().setNoTrampolines();
    Config.addCommandLine(Table->getOptionName(T::no_trampolines), true);
  }

  // --copy-farcalls-from-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::copy_farcalls_from_file))
    Config.getOptions().setCopyFarCallsFromFile(arg->getValue());

  // --noreuse-trampolines-from-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::no_reuse_trampolines_file))
    Config.getOptions().setNoReuseOfTrampolinesFile(arg->getValue());

  // --force-dynamic
  if (Args.hasArg(T::force_dynamic))
    Config.getOptions().setForceDynamic();

  // -flto
  bool opt_flto = Args.hasArg(T::flto);
  Config.getOptions().setLTO(opt_flto);
  Config.addCommandLine(Table->getOptionName(T::flto), opt_flto);

  // --{no-,}fat-lto-objects / -f{no-,}fat-lto-objects
  bool fatLTOObjects =
      Args.hasFlag(T::fat_lto_objects, T::no_fat_lto_objects, false);
  Config.getOptions().setFatLTOObjects(fatLTOObjects);
  Config.addCommandLine(Table->getOptionName(T::fat_lto_objects),
                        fatLTOObjects);

  // --save-temps
  Config.getOptions().setSaveTemps(Args.hasArg(T::save_temps));

  if (const Arg *arg = Args.getLastArg(T::save_temps_EQ)) {
    Config.getOptions().setSaveTempsDir(arg->getValue());
    Config.getOptions().setSaveTemps(true);
  }

  // --flto-options
  std::vector<std::string> ltoOptions;
  for (auto *arg : Args.filtered(T::flto_options)) {
    Config.getOptions().setLTOOptions(arg->getValue());
    ltoOptions.push_back(arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::flto_options), ltoOptions);

  // Cache options must be known when Module enables linker-script hashing.
  if (const auto *Arg = Args.getLastArg(T::thinlto_cache_dir_eq))
    Config.getOptions().setLTOOptions("cache=" + std::string(Arg->getValue()));

  // --[no-]align-segments
  // This flag sets the same thing as --script, -T, --omagic, -N. Since
  // these flags require alignment to be false, they will take precedence over
  // --align-segments.
  if (Args.hasArg(T::align_segments, T::no_align_segments) &&
      !Args.hasArg(T::T, T::omagic)) {
    bool alignSegments =
        Args.hasFlag(T::align_segments, T::no_align_segments, /*default=*/true);
    Config.getOptions().setAlignSegments(alignSegments);
  }

  bool enableFatalInternalErrors = Args.hasFlag(
      T::fatal_internal_errors, T::no_fatal_internal_errors, /*default=*/false);
  Config.getOptions().setFatalInternalErrors(enableFatalInternalErrors);

  // set up entry point from -e
  if (llvm::opt::Arg *arg = Args.getLastArg(T::entrypoint)) {
    Config.getOptions().setEntry(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::entrypoint), arg->getValue());
  }

  // --wrap
  std::vector<std::string> wrapString;
  for (auto *arg : Args.filtered(T::wrap)) {
    std::string wname = arg->getValue();
    wrapString.push_back(wname);
    // FIXME: No need for string saver here!
    std::string to_wrap_str = eld::Saver.save("__wrap_" + wname).str();
    Config.getOptions().getRenameMap().insert(
        std::make_pair(wname, to_wrap_str));

    // add __real_wname -> wname
    std::string from_real_str = eld::Saver.save("__real_" + wname).str();
    // Undefined behavior!
    Config.getOptions().getRenameMap().insert(
        std::make_pair(from_real_str, wname));
  } // end of for
  if (Args.hasArg(T::wrap))
    Config.addCommandLine(Table->getOptionName(T::wrap), wrapString);

  // -z option
  for (auto *Arg : Args.filtered(T::dash_z)) {
    StringRef ZOpt = Arg->getValue();
    uint64_t Zval = 0;
    std::string ZStr;
    eld::ZOption::ZOptionKind ZKind = eld::ZOption::Unknown;
    auto Option = ZOpt.split('=');
    if (Option.first == "dead-reloc-in-nonalloc") {
      ZKind = eld::ZOption::DeadRelocInNonAlloc;
      ZStr = Option.second.str();
    } else if (ZOpt == "combreloc")
      ZKind = eld::ZOption::CombReloc;
    else if (ZOpt == "nocombreloc")
      ZKind = eld::ZOption::NoCombReloc;
    else if (ZOpt == "global")
      ZKind = eld::ZOption::Global;
    else if (ZOpt == "defs")
      ZKind = eld::ZOption::Defs;
    else if (ZOpt == "initfirst")
      ZKind = eld::ZOption::InitFirst;
    else if (ZOpt == "muldefs")
      ZKind = eld::ZOption::MulDefs;
    else if (ZOpt == "nocopyreloc")
      ZKind = eld::ZOption::NoCopyReloc;
    else if (ZOpt == "relro")
      ZKind = eld::ZOption::Relro;
    else if (ZOpt == "norelro")
      ZKind = eld::ZOption::NoRelro;
    else if (ZOpt == "lazy")
      ZKind = eld::ZOption::Lazy;
    else if (ZOpt == "now")
      ZKind = eld::ZOption::Now;
    else if (ZOpt == "text")
      ZKind = eld::ZOption::Text;
    else if (ZOpt == "notext")
      ZKind = eld::ZOption::NoText;
    else if (ZOpt == "noexecstack")
      ZKind = eld::ZOption::NoExecStack;
    else if (ZOpt == "nognustack")
      ZKind = eld::ZOption::NoGnuStack;
    else if (ZOpt == "separate-code")
      ZKind = eld::ZOption::SeparateCode;
    else if (ZOpt == "noseparate-code")
      ZKind = eld::ZOption::NoSeparateCode;
    else if (ZOpt == "separate-loadable-segments")
      ZKind = eld::ZOption::SeparateLoadableSegments;
    else if (ZOpt == "execstack")
      ZKind = eld::ZOption::ExecStack;
    else if (ZOpt == "nodelete") {
      ZKind = eld::ZOption::NoDelete;
    } else if (ZOpt == "force-bti") {
      ZKind = eld::ZOption::ForceBTI;
    } else if (ZOpt == "pac-plt") {
      ZKind = eld::ZOption::ForcePACPLT;
    } else if (ZOpt.starts_with("common-page-size=")) {
      ZKind = eld::ZOption::CommPageSize;
      ZOpt.drop_front(17).getAsInteger(0, Zval);
    } else if (ZOpt.starts_with("max-page-size=")) {
      ZKind = eld::ZOption::MaxPageSize;
      ZOpt.drop_front(14).getAsInteger(0, Zval);
    }
    if (ZKind == eld::ZOption::Unknown) {
      Config.raise(Diag::warn_unsupported_option) << "-z " + ZOpt.str();
      continue;
    }
    eld::Expected<void> Result =
        ZKind == eld::ZOption::DeadRelocInNonAlloc
            ? Config.getOptions().addZOption(eld::ZOption(ZKind, ZStr))
            : Config.getOptions().addZOption(eld::ZOption(ZKind, Zval));
    if (!Result) {
      Config.raiseDiagEntry(std::move(Result.error()));
      return false;
    }
  }

  // --image-base
  if (llvm::opt::Arg *arg = Args.getLastArg(T::image_base, T::Ttext_segment)) {
    llvm::StringRef value = arg->getValue();
    bool IsTextSegment = arg->getOption().matches(T::Ttext_segment);
    llvm::StringRef AddressValue = value;
    if (IsTextSegment)
      AddressValue.consume_front_insensitive("0x");
    uint64_t addr = 0;
    if (AddressValue.getAsInteger(IsTextSegment ? 16 : 0, addr)) {
      if (IsTextSegment)
        errs() << "Invalid value for" << arg->getOption().getPrefixedName()
               << ": " << arg->getValue() << "\n";
      else
        Config.raise(Diag::err_invalid_image_base) << value;
      return false;
    }
    Config.getOptions().setImageBase(addr);
    Config.getOptions().getSegmentAddressMap()["text-segment"] = addr;
    if (Config.getOptions().hasMaxPageSize() &&
        (addr % Config.getOptions().getMaxPageSize()) != 0)
      Config.raise(Diag::warn_image_base_not_multiple_page_size) << value;
    Config.addCommandLine(Table->getOptionName(arg->getOption().getID()),
                          value);
  }

  // --section-start=section=addr
  for (llvm::opt::Arg *arg : Args.filtered(T::section_start)) {
    llvm::StringRef value = arg->getValue();
    const size_t pos = value.find('=');
    uint64_t addr = 0;
    if (value.substr(pos + 1).getAsInteger(0, addr)) {
      errs() << "Invalid value for" << arg->getOption().getPrefixedName()
             << ": " << arg->getValue() << "\n";
      return false;
    }
    Config.getOptions().getAddressMap().insert(
        std::make_pair(value.substr(0, pos), addr));
  }

  if (llvm::opt::Arg *arg = Args.getLastArg(T::orphan_handling)) {
    llvm::StringRef value = arg->getValue();
    if (!Config.getOptions().setOrphanHandlingMode(value)) {
      errs() << "Invalid value for" << arg->getOption().getPrefixedName()
             << ": " << arg->getValue() << "\n";
      return false;
    }
  }

  // -Tbss=value
  if (llvm::opt::Arg *arg = Args.getLastArg(T::Tbss)) {
    llvm::StringRef value = arg->getValue();
    uint64_t addr = 0;
    if (value.getAsInteger(0, addr)) {
      errs() << "Invalid value for" << arg->getOption().getPrefixedName()
             << ": " << arg->getValue() << "\n";
      return false;
    }
    Config.getOptions().getSegmentAddressMap()["bss"] = addr;
  }

  // -Tdata=value
  if (llvm::opt::Arg *arg = Args.getLastArg(T::Tdata)) {
    llvm::StringRef value = arg->getValue();
    uint64_t addr = 0;
    if (value.getAsInteger(0, addr)) {
      errs() << "Invalid value for" << arg->getOption().getPrefixedName()
             << ": " << arg->getValue() << "\n";
      return false;
    }
    Config.getOptions().getSegmentAddressMap()["data"] = addr;
  }

  // -Ttext=value
  if (llvm::opt::Arg *arg = Args.getLastArg(T::Ttext)) {
    llvm::StringRef value = arg->getValue();
    uint64_t addr = 0;
    if (value.getAsInteger(0, addr)) {
      errs() << "Invalid value for" << arg->getOption().getPrefixedName()
             << ": " << arg->getValue() << "\n";
      return false;
    }
    Config.getOptions().getSegmentAddressMap()["text"] = addr;
  }

  // --dynamic-list
  for (auto *Arg : Args.filtered(T::dynamic_list))
    Config.getOptions().getDynList().emplace(Arg->getValue());
  if (Config.getOptions().getDynList().size())
    Config.getOptions().setDynamicList();

  // --version-script
  for (auto *Arg : Args.filtered(T::version_script))
    Config.getOptions().getVersionScripts().emplace(Arg->getValue());
  Config.getOptions().setAllowUndefinedVersion(
      Args.hasFlag(T::undefined_version, T::no_undefined_version,
                   /*default=*/true));

  // --default-symver
  if (Args.hasArg(T::default_symver))
    Config.getOptions().setDefaultSymver();

  // --extern-list
  for (auto *Arg : Args.filtered(T::extern_list))
    Config.getOptions().getExternList().emplace(Arg->getValue());

  // Helper lambda to parse and add a single "pattern=filename" remap entry.
  auto addRemapEntry = [&](llvm::StringRef Value) -> bool {
    auto EqPos = Value.find('=');
    if (EqPos == llvm::StringRef::npos) {
      Config.raise(Diag::err_remap_inputs_bad_format) << Value.str();
      return false;
    }
    GeneralOptions::RemapEntry Entry;
    Entry.Pattern = Value.substr(0, EqPos).str();
    Entry.Replacement = Value.substr(EqPos + 1).str();
    Config.getOptions().getRemapInputs().push_back(std::move(Entry));
    return true;
  };

  // --remap-inputs=pattern=filename
  for (auto *Arg : Args.filtered(T::remap_inputs))
    if (!addRemapEntry(Arg->getValue()))
      return false;

  // --remap-inputs-file=file
  for (auto *Arg : Args.filtered(T::remap_inputs_file)) {
    std::string FilePath = Arg->getValue();
    std::vector<std::string> Lines;
    if (std::error_code EC = eld::sys::fs::loadFileContents(FilePath, Lines)) {
      Config.raise(Diag::err_remap_inputs_file_not_found)
          << FilePath << EC.message();
      return false;
    }
    for (const std::string &Line : Lines) {
      llvm::StringRef LineRef(Line);
      // Strip comments (# to end of line).
      auto HashPos = LineRef.find('#');
      if (HashPos != llvm::StringRef::npos)
        LineRef = LineRef.substr(0, HashPos);
      LineRef = LineRef.trim();
      if (LineRef.empty())
        continue;
      // Allow whitespace or = as separator between pattern and filename.
      llvm::StringRef Pattern, Replacement;
      auto EqPos = LineRef.find('=');
      auto SpPos = LineRef.find_first_of(" \t");
      if (EqPos != llvm::StringRef::npos &&
          (SpPos == llvm::StringRef::npos || EqPos < SpPos)) {
        Pattern = LineRef.substr(0, EqPos).trim();
        Replacement = LineRef.substr(EqPos + 1).trim();
      } else if (SpPos != llvm::StringRef::npos) {
        Pattern = LineRef.substr(0, SpPos).trim();
        Replacement = LineRef.substr(SpPos).trim();
      } else {
        Config.raise(Diag::err_remap_inputs_bad_format) << Line;
        return false;
      }
      GeneralOptions::RemapEntry Entry;
      Entry.Pattern = Pattern.str();
      Entry.Replacement = Replacement.str();
      Config.getOptions().getRemapInputs().push_back(std::move(Entry));
    }
  }

  // --exclude-lto-filelist
  std::vector<std::string> ltoExcludes;
  std::vector<std::string> ltoincludes;
  if (Config.getOptions().hasLTO()) {
    for (auto *Arg : Args.filtered(T::exclude_lto_filelist)) {
      Config.getOptions().getExcludeLTOFiles().emplace(Arg->getValue());
      ltoExcludes.push_back(Arg->getValue());
    }
  } else {
    // --include-lto-filelist
    for (auto *Arg : Args.filtered(T::include_lto_filelist)) {
      Config.getOptions().getIncludeLTOFiles().emplace(Arg->getValue());
      ltoincludes.push_back(Arg->getValue());
    }
  }
  Config.addCommandLine(Table->getOptionName(T::exclude_lto_filelist),
                        ltoExcludes);
  Config.addCommandLine(Table->getOptionName(T::include_lto_filelist),
                        ltoincludes);

  // --exclude-libs
  for (auto *Arg : Args.filtered(T::exclude_libs)) {
    llvm::StringRef list = Arg->getValue();
    while (list.size()) {
      auto libs = list.split(',');
      Config.getOptions().getExcludeLIBS().insert(libs.first.str());
      list = libs.second;
    }
  }

  // --no-verify
  if (Args.hasArg(T::no_verify))
    Config.getOptions().setVerifyLink(false);

  // --allow-incompatible-section-mix
  if (Args.hasArg(T::allow_incompatible_section_mix))
    Config.getOptions().setAllowIncompatibleSectionsMix(true);

  if (llvm::opt::Arg *arg = Args.getLastArg(T::output_file)) {
    std::string outputFileName = arg->getValue();
    Config.getOptions().setOutputFileName(outputFileName);
    Config.addCommandLine(Table->getOptionName(T::output_file),
                          outputFileName.c_str());
    Config.getOptions().setEmitOutputFile(
        !eld::utility::isNullDevice(outputFileName));
  }

  std::string conflictingOption;

  // -shared
  // This must occur after -pie/-no-pie is processed so the PIE mode is set
  // correctly.
  if (Args.getLastArg(T::shared)) {
    Config.getOptions().setShared();
    Config.setOutputKind(eld::LinkerConfig::OutputKind::SharedLibrary);
    conflictingOption = "shared";
  } else if (Config.getOptions().isPIE()) {
    Config.setOutputKind(eld::LinkerConfig::OutputKind::Executable);
    conflictingOption = "pie";
  } else if (Args.getLastArg(T::relocatable)) {
    Config.setOutputKind(eld::LinkerConfig::OutputKind::Relocatable);
    conflictingOption = "relocatable";
    if (Args.hasArg(T::gc_sections))
      Config.raise(Diag::warn_gc_sections_relocatable);
  } else
    Config.setOutputKind(eld::LinkerConfig::OutputKind::Executable);

  Arg *ICFArg = Args.getLastArg(T::icf);
  std::optional<GeneralOptions::ICFMode> ParsedICF;
  if (ICFArg) {
    StringRef Mode = ICFArg->getValue();
    if (Mode == "all")
      ParsedICF = GeneralOptions::ICFMode::All;
    else if (Mode == "safe")
      ParsedICF = GeneralOptions::ICFMode::Safe;
    else if (Mode == "none")
      ParsedICF = GeneralOptions::ICFMode::None;
    else {
      Config.raise(Diag::invalid_value_for_option) << "--icf" << Mode;
      return false;
    }
  }

  // Disable --gc-sections, --print-gc-sections for Partial Linking.
  if (!Config.isLinkPartial()) {
    // --[no-]gc-sections
    bool enableGC =
        Args.hasFlag(T::gc_sections, T::no_gc_sections, /*default=*/false);
    Config.getOptions().setGCSections(enableGC);
    Config.addCommandLine(Table->getOptionName(T::gc_sections), enableGC);
    // --print-gc-sections
    Config.getOptions().setPrintGCSections(Args.hasArg(T::print_gc_sections));

    if (ParsedICF) {
      Config.getOptions().setICFMode(*ParsedICF);
      Config.addCommandLine(Table->getOptionName(T::icf), ICFArg->getValue());
    }
    Config.getOptions().setPrintICFSections(Args.hasArg(T::print_icf_sections));
  } else {
    // ICF is not supported for partial links.
    if (ParsedICF && *ParsedICF != GeneralOptions::ICFMode::None) {
      Config.raise(Diag::err_icf_relocatable) << ICFArg->getValue();
      return false;
    }
    if (Args.hasArg(T::print_icf_sections))
      Config.raise(Diag::warn_incompatible_option)
          << "-print-icf-sections" << "relocatable";
  }

  // Disable emit relocs if -shared/-pie/relocatable
  if (Config.getOptions().getEmitRelocs() && !conflictingOption.empty()) {
    Config.raise(Diag::warn_incompatible_option)
        << "-emit-relocs" << conflictingOption;
    Config.getOptions().setEmitRelocs(false);
    Config.getOptions().setEmitGNUCompatRelocs(false);
  }

  if ((Config.getOptions().getEmitRelocs() || Config.isLinkPartial()) &&
      (Config.getOptions().getStripSymbolMode() !=
       eld::GeneralOptions::KeepAllSymbols)) {
    Config.raise(Diag::warn_strip_symbols) << "-emit-relocs/-r";
    Config.getOptions().setStripSymbols(eld::GeneralOptions::KeepAllSymbols);
  }

  //
  // Thread Options.
  //
  if (llvm::opt::Arg *arg =
          Args.getLastArg(T::threads, T::no_threads, T::enable_threads)) {
    switch (arg->getOption().getID()) {
    case T::threads: {
      Config.getOptions().enableThreads();
      Config.addCommandLine(Table->getOptionName(T::threads), true);
      break;
    }
    case T::no_threads: {
      Config.getOptions().disableThreads();
      Config.getOptions().setNumThreads(1);
      Config.addCommandLine(Table->getOptionName(T::threads), false);
      break;
    }
    case T::enable_threads: {
      llvm::StringRef Opt = arg->getValue();
      if (Opt == "all") {
        Config.setGlobalThreadingEnabled();
        Config.getOptions().enableThreads();
      } else {
        errs() << "Invalid value for" << arg->getOption().getPrefixedName()
               << ": " << arg->getValue() << "\n";
        return false;
      }
      break;
    }
    default:
      break;
    }
  }

  if (Config.getOptions().getThreadsEnabled()) {
    // --thread-count
    int numThreads =
        getInteger(Args, T::thread_count, std::thread::hardware_concurrency());
    Config.getOptions().setNumThreads(numThreads);
    Config.addCommandLine(Table->getOptionName(T::thread_count),
                          std::to_string(numThreads).c_str());
  }

  //
  // SymDef Options.
  //

  // --symdef
  if (Args.getLastArg(T::symdef))
    Config.getOptions().setSymDef();

  // --symdef-file=<file>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::symdef_file))
    Config.getOptions().setSymDefFile(arg->getValue());

  // --symdef-style=<style>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::symdef_style)) {
    if (!Config.getOptions().setSymDefFileStyle(arg->getValue())) {
      Config.raise(Diag::error_invalid_option_symdef_style) << arg->getValue();
      return false;
    }
    Config.setSymDefStyle(Config.getOptions().getSymDefFileStyle());
  }

  // Disable symdef if -shared/-pie/-relocatable
  if (Config.getOptions().getSymDef() && !conflictingOption.empty()) {
    Config.raise(Diag::warn_incompatible_option)
        << "-symdef/--symdef-file" << conflictingOption;
    Config.getOptions().setSymDef(false);
  }

  // These options override the object-file undefined policy in argument order.
  Config.getOptions().setNoUndefined(false);
  for (auto *Arg :
       Args.filtered(T::no_undefined, T::dash_z, T::unresolved_symbols)) {
    if (Arg->getOption().matches(T::no_undefined) ||
        (Arg->getOption().matches(T::dash_z) &&
         StringRef(Arg->getValue()) == "defs")) {
      Config.getOptions().setNoUndefined(true);
    } else if (Arg->getOption().matches(T::unresolved_symbols)) {
      if (!Config.getOptions().setUnresolvedSymbolPolicy(Arg->getValue())) {
        errs() << "Invalid value for" << Arg->getOption().getPrefixedName()
               << ": " << Arg->getValue() << "\n";
        return false;
      }
      Config.getOptions().setNoUndefined(false);
    }
  }

  // --demangle-style, --[no-]demangle
  if (llvm::opt::Arg *arg =
          Args.getLastArg(T::demangle_style, T::demangle, T::no_demangle)) {
    switch (arg->getOption().getID()) {
    case T::demangle_style: {
      if (!Config.getOptions().setDemangleStyle(arg->getValue())) {
        errs() << "Invalid value for" << arg->getOption().getPrefixedName()
               << ": " << arg->getValue() << "\n";
        return false;
      }
      break;
    }
    case T::demangle: {
      Config.getOptions().setDemangleStyle("demangle");
      break;
    }
    case T::no_demangle: {
      Config.getOptions().setDemangleStyle("none");
      break;
    }
    default:
      break;
    }
  }

  /// --progress-bar
  if (Args.getLastArg(T::progress_bar))
    Config.getOptions().setShowProgressBar();

  std::optional<std::string> reproduceFileName;
  auto getDefaultReproduceFileName = [&]() -> std::string {
    std::string OutputFileName = Config.getOptions().outputFileName();
    // A null device is not a regular output path in which a sibling tarball
    // can be created. Use a portable name in the current directory.
    if (eld::utility::isNullDevice(OutputFileName))
      return std::string("reproduce.tar");
    return OutputFileName + ".tar";
  };
  // --reproduce <tarfilename>|default
  // When the special value "default" is given, the tar filename defaults to
  // <output>.tar (where <output> is the -o filename, or "a.out" if not set).
  if (llvm::opt::Arg *arg = Args.getLastArg(T::reproduce)) {
    Config.getOptions().setRecordInputfiles();
    llvm::StringRef val = arg->getValue();
    reproduceFileName =
        (val == "default") ? getDefaultReproduceFileName() : val.str();
  }

  // --reproduce-compressed
  if (llvm::opt::Arg *arg = Args.getLastArg(T::reproduce_compressed)) {
    Config.getOptions().setRecordInputfiles();
    Config.getOptions().setCompressReproduceTar();
    reproduceFileName = arg->getValue();
  }

  // --reproduce-on-fail <tarfilename>|default
  // Same "default" keyword logic as --reproduce.
  if (llvm::opt::Arg *arg = Args.getLastArg(T::reproduce_on_fail)) {
    Config.getOptions().setReproduceOnFail(true);
    llvm::StringRef val = arg->getValue();
    reproduceFileName =
        (val == "default") ? getDefaultReproduceFileName() : val.str();
  }

  if (reproduceFileName)
    Config.getOptions().setTarFile(*reproduceFileName);

  std::optional<std::string> reproduceInEnvironment =
      llvm::sys::Process::GetEnv("ELD_REPRODUCE_CREATE_TAR");

  if (reproduceInEnvironment && !Config.getOptions().getRecordInputFiles()) {
    Config.getOptions().setRecordInputfiles();
    llvm::SmallString<256> outputPath;
    std::error_code EC =
        llvm::sys::fs::createTemporaryFile("reproduce", "tar", outputPath);
    if (EC) {
      Config.raise(Diag::unable_to_create_temporary_file)
          << "reproduce.tar" << EC.message();
      return false;
    }
    Config.getOptions().setTarFile(outputPath.str().str());
    if (Config.getPrinter()->isVerbose())
      Config.raise(Diag::reproduce_in_env);
  }

  // --mapping-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::mapping_file)) {
    Config.getOptions().setHasMappingFile(true);
    Config.getOptions().setMappingFileName(arg->getValue());
    eld::MappingFileReader reader(arg->getValue());
    if (!reader.readMappingFile(Config))
      Config.raise(Diag::unable_to_find_mapping_file)
          << Config.getOptions().getMappingFileName();
  }

  // --dump-mapping-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dump_mapping_file)) {
    Config.getOptions().setDumpMappings(true);
    Config.getOptions().setMappingDumpFile(arg->getValue());
  }

  // --dump-response-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dump_response_file)) {
    Config.getOptions().setDumpResponse(true);
    Config.getOptions().setResponseDumpFile(arg->getValue());
  }

  // --summary
  if (Args.getLastArg(T::summary))
    Config.getOptions().setDisplaySummary();

  // --allow-bss-conversion
  if (Args.hasArg(T::allow_bss_conversion))
    Config.getOptions().setAllowBSSConversion(true);

  // --no-dynamic-linker
  if (Args.hasArg(T::no_dynamic_linker))
    Config.getOptions().setHasDynamicLinker(false);

  // --unique-output-sections
  if (Args.hasArg(T::unique_output_sections)) {
    if (Config.isLinkPartial())
      Config.getOptions().setEmitUniqueOutputSections(true);
    else
      Config.raise(Diag::unique_output_sections_unsupported);
  }

  // --global-merge-non-alloc-strings
  if (Args.hasArg(T::global_merge_non_alloc_strings))
    Config.getOptions().enableGlobalStringMerge();

  // --trace-linker-script
  if (Args.hasArg(T::trace_linker_script))
    checkAndRaiseTraceDiagEntry(Config.getOptions().setTrace("linker-script"));

  // -Wall support
  for (auto *Arg : Args.filtered(T::W)) {
    Config.setWarningOption(Arg->getValue());
  }

  if (Args.hasArg(T::use_old_style_trampoline_name))
    Config.setUseOldStyleTrampolineName(true);

  // --[no-]check-sections
  if (Args.hasFlag(T::enable_overlap_checks, T::disable_overlap_checks,
                   /*default=*/true))
    Config.getOptions().setEnableCheckSectionOverlaps();
  else
    Config.getOptions().setDisableCheckSectionOverlaps();

  if (Args.hasArg(T::thin_archive_rule_matching_compatibility))
    Config.getOptions().setThinArchiveRuleMatchingCompatibility();

  // --sort-common
  if (Args.hasArg(T::sort_common))
    Config.getOptions().setSortCommon();

  // --sort-common=ascending/descending
  if (llvm::opt::Arg *arg = Args.getLastArg(T::sort_common_val)) {
    if (!Config.getOptions().setSortCommon(arg->getValue())) {
      Config.raise(Diag::invalid_option) << arg->getValue() << "sort-common";
      return false;
    }
  }

  // --sort-section=alignment/name
  if (llvm::opt::Arg *arg = Args.getLastArg(T::sort_section)) {
    if (!Config.getOptions().setSortSection(arg->getValue())) {
      Config.raise(Diag::invalid_option) << arg->getValue() << "sort-section";
      return false;
    }
  }

  // --print-memory-usage
  Config.getOptions().setShowPrintMemoryUsage(
      Args.hasArg(T::print_memory_usage));

  if (Args.hasArg(T::build_id))
    Config.getOptions().setDefaultBuildID();

  if (auto *Arg = Args.getLastArg(T::build_id_val))
    Config.getOptions().setBuildIDValue(Arg->getValue());

  // --ignore-unknown-opts
  if (Args.hasArg(T::ignore_unknown_opts))
    Config.getOptions().setIgnoreUnknownOptions();

  // --[no-]omagic, -N
  bool omagic = Args.hasFlag(T::omagic, T::no_omagic, /*default=*/false);
  Config.getOptions().setOMagic(omagic);
  if (omagic)
    Config.getOptions().setAlignSegments(false);

  // --plugin-activity-file=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::PluginActivityFile)) {
    Config.getOptions().setPluginActivityLogFile(A->getValue());
  }

  // --archive-member-report=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::ArchiveMemberReportFile)) {
    Config.getOptions().setArchiveMemberReportFile(A->getValue());
  }

  // --emit-symbol-resolution-report=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::SymbolResolutionReportFile)) {
    Config.getOptions().setSymbolResolutionReportFile(A->getValue());
  }

  if (Args.hasArg(T::use_old_rule_matching))
    Config.getOptions().setUseOldRuleMatching(true);

  Config.getOptions().setUnknownOptions(Args.getAllArgValues(T::UNKNOWN));
  return true;
}

template <class T>
bool GnuLdDriver::createInputActions(llvm::opt::InputArgList &Args,
                                     std::vector<eld::InputAction *> &Actions) {
  // # of regular objects, script, and namespec.
  size_t input_num = 0;
  int GroupMatchCount = 0;
  int LibMatchCount = 0;
  bool HasVersionAction = false;
  size_t ReplayBeginIndex = 0;
  size_t ReplayEndIndex = 0;
  bool HasReplayInputRange = false;
  if (Config.getReproduceTarReader()) {
    llvm::opt::Arg *ReplayBegin = Args.getLastArg(T::replay_begin_internal);
    llvm::opt::Arg *ReplayEnd = Args.getLastArg(T::replay_end_internal);
    if (ReplayBegin && ReplayEnd &&
        ReplayBegin->getIndex() < ReplayEnd->getIndex()) {
      ReplayBeginIndex = ReplayBegin->getIndex();
      ReplayEndIndex = ReplayEnd->getIndex();
      HasReplayInputRange = true;
    }
  }

  for (llvm::opt::Arg *arg : Args) {
    switch (arg->getOption().getID()) {
    // -T script, --default-script
    case T::default_script: {
      // --default-script is used only if a script is not specified.
      if (Args.hasArg(T::T))
        break;
    }
      LLVM_FALLTHROUGH;

    case T::T: {
      Config.getOptions().getScriptList().push_back(arg->getValue());
      Actions.push_back(eld::make<eld::ScriptAction>(
          arg->getValue(), eld::ScriptFile::LDScript, Config.getPrinter()));
      ++input_num;
    } break;

    case T::R: {
      Config.getOptions().getScriptList().push_back(arg->getValue());
      Actions.push_back(eld::make<eld::JustSymbolsAction>(arg->getValue(),
                                                          Config.getPrinter()));
      ++input_num;
    } break;

    // --defsym=symbol=expr
    case T::defsym: {
      Actions.push_back(
          eld::make<eld::DefSymAction>(arg->getValue(), Config.getPrinter()));
    } break;

    // -l namespec
    case T::l:
    case T::namespec: {
      Actions.push_back(
          eld::make<eld::NamespecAction>(arg->getValue(), Config.getPrinter()));
      ++input_num;
    } break;

    // --whole-archive
    case T::whole_archive:
      Actions.push_back(
          eld::make<eld::WholeArchiveAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::whole_archive), true);
      break;

    // --no-whole-archive
    case T::no_whole_archive:
      Actions.push_back(
          eld::make<eld::NoWholeArchiveAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::whole_archive), false);
      break;

    // --as-needed
    case T::as_needed:
      Actions.push_back(eld::make<eld::AsNeededAction>(Config.getPrinter()));
      break;

    // --no-as-needed
    case T::no_as_needed:
      Actions.push_back(eld::make<eld::NoAsNeededAction>(Config.getPrinter()));
      break;

    // --push-state
    case T::push_state:
      Actions.push_back(eld::make<eld::PushStateAction>(Config.getPrinter()));
      break;

    // --pop-state
    case T::pop_state:
      Actions.push_back(eld::make<eld::PopStateAction>(Config.getPrinter()));
      break;

    // FIXME: Shouldn't we also add -call_shared here?
    // -Bdynamic
    case T::Bdynamic:
    case T::dynamic:
      Actions.push_back(eld::make<eld::BDynamicAction>(Config.getPrinter()));
      break;

    // FIXME: Shouldn't we also add -dn, -non_shared and -Bstatic here?
    // -Bstatic
    case T::static_link:
      Actions.push_back(eld::make<eld::BStaticAction>(Config.getPrinter()));
      break;

    // --start-group
    case T::start_group: {
      if (arg->getNumValues() == 0 && Config.showCommandLineWarnings())
        Config.raise(Diag::warn_group_is_empty);
      if (GroupMatchCount) {
        Config.raise(Diag::nested_group_not_allowed);
        Config.raise(Diag::linking_had_errors) << getOutputFileName();
        return false;
      }
      ++GroupMatchCount;
      Actions.push_back(eld::make<eld::StartGroupAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::start_group), true);
    } break;

    // --end-group
    case T::end_group: {
      --GroupMatchCount;
      Actions.push_back(eld::make<eld::EndGroupAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::end_group), true);
    } break;

    // --start-lib
    case T::start_lib: {
      if (arg->getNumValues() == 0 && Config.showCommandLineWarnings())
        Config.raise(Diag::warn_lib_is_empty);
      if (LibMatchCount) {
        Config.raise(Diag::nested_lib_not_allowed);
        Config.raise(Diag::linking_had_errors) << getOutputFileName();
        return false;
      }
      ++LibMatchCount;
      Actions.push_back(eld::make<eld::StartLibAction>(Config.getPrinter(),
                                                       /*IsThin=*/false));
      Config.addCommandLine(Table->getOptionName(T::start_lib), true);
    } break;

    // --start-lib-thin
    case T::start_lib_thin: {
      if (arg->getNumValues() == 0 && Config.showCommandLineWarnings())
        Config.raise(Diag::warn_lib_is_empty);
      if (LibMatchCount) {
        Config.raise(Diag::nested_lib_not_allowed);
        Config.raise(Diag::linking_had_errors) << getOutputFileName();
        return false;
      }
      ++LibMatchCount;
      Actions.push_back(
          eld::make<eld::StartLibAction>(Config.getPrinter(), /*IsThin=*/true));
      Config.addCommandLine(Table->getOptionName(T::start_lib_thin), true);
    } break;

    // --end-lib
    case T::end_lib: {
      --LibMatchCount;
      Actions.push_back(eld::make<eld::EndLibAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::end_lib), true);
    } break;

    // --end-lib-thin
    case T::end_lib_thin: {
      --LibMatchCount;
      Actions.push_back(eld::make<eld::EndLibAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::end_lib_thin), true);
    } break;

    case T::input_format: {
      Actions.push_back(eld::make<eld::InputFormatAction>(arg->getValue(),
                                                          Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::input_format), true);
    } break;

    case T::INPUT: {
      // Only inputs originating from replay response expansion should be
      // treated as replay-backed. User positional inputs after --replay remain
      // regular filesystem inputs.
      if (HasReplayInputRange && arg->getIndex() > ReplayBeginIndex &&
          arg->getIndex() < ReplayEndIndex) {
        Actions.push_back(eld::make<eld::ReplayInputFileAction>(
            arg->getValue(), Config.getPrinter()));
      } else {
        Actions.push_back(eld::make<eld::InputFileAction>(arg->getValue(),
                                                          Config.getPrinter()));
      }
      ++input_num;
    } break;

    // -v prints the version banner and lets linking continue. Unlike
    // --version, -v only short-circuits when there are no real inputs.
    case T::v: {
      Actions.push_back(
          eld::make<eld::VersionAction>(SupportedTargets, Config.getPrinter()));
      HasVersionAction = true;
    } break;

    default:
      break;
    }
  }

  if (GroupMatchCount != 0) {
    Config.raise(Diag::mismatched_group);
    Config.raise(Diag::linking_had_errors) << getOutputFileName();
    return false;
  }

  if (LibMatchCount != 0) {
    Config.raise(Diag::mismatched_lib);
    Config.raise(Diag::linking_had_errors) << getOutputFileName();
    return false;
  }

  if (input_num == 0 && !HasVersionAction) {
    Config.raise(Diag::err_no_inputs);
    Config.raise(Diag::linking_had_errors) << getOutputFileName();
    return false;
  }

  return true;
}

// march values for RISCV can also be rv32i, rv32g, rv32imc, rv64 etc
// These need to be converted to riscv32 or riscv64 for LLVM target
// registry entry to be found by the driver.
static inline std::string parseMarchShortName(llvm::StringRef ShortName) {
  if (ShortName.starts_with("rv32"))
    return "riscv32";
  else if (ShortName.starts_with("rv64"))
    return "riscv64";
  else
    return ShortName.str();
}

template <class T>
bool GnuLdDriver::processTargetOptions(llvm::opt::InputArgList &Args) {
  llvm::Triple triple;
  int marchPos = -1, mtriplePos = -1;
  // -mtriple.
  if (llvm::opt::Arg *arg = Args.getLastArg(T::mtriple)) {
    triple.setTriple(arg->getValue());
    if (arg->getValue() != nullptr)
      mtriplePos = arg->getIndex();
  } else {
    if (!Config.getTargetOptions().hasTriple())
      triple.setTriple(llvm::sys::getDefaultTargetTriple());
    else
      triple = Config.getTargetOptions().getTriple();
  }

  // -march=value
  std::string march;
  if (llvm::opt::Arg *arg = Args.getLastArg(T::march)) {
    march = arg->getValue();
    if (!march.empty()) {
      marchPos = arg->getIndex();
      march = parseMarchShortName(march);
    }
    Config.getTargetOptions().setArch(march);
    Config.addCommandLine(Table->getOptionName(T::march), arg->getValue());
  }

  if ((marchPos == -1) && (mtriplePos == -1)) {
    std::string Arch = Config.getTargetOptions().getArch();
    if (Arch != triple.getArchTypeName(triple.getArch()))
      triple.setTriple(Arch);
  } else if ((marchPos != -1) && mtriplePos == -1) {
    // If a triple is not passed in the command line, lets infer the triple from
    // march only if the architecture from the triple is not the same as
    // march.
    if (march != triple.getArchTypeName(triple.getArch()))
      triple.setTriple(march);
  } else if (marchPos > mtriplePos) {
    triple.setTriple(march);
  } else if (mtriplePos > marchPos) {
    Config.getTargetOptions().setArch(
        triple.getArchTypeName(triple.getArch()).str());
  }

  if (llvm::opt::Arg *arg = Args.getLastArg(T::mcpu))
    Config.getTargetOptions().setTargetCPU(arg->getValue());

  // --mabi=value
  if (llvm::opt::Arg *arg = Args.getLastArg(T::mabi)) {
    llvm::StringRef abi(arg->getValue());
    if (abi.size()) {
      Config.getOptions().setABIString(arg->getValue());
      Config.getOptions().setValidateArchOptions();
      Config.addCommandLine(Table->getOptionName(T::mabi), arg->getValue());
    }
  }

  // -m <emulation>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::emulation)) {
    Config.getOptions().setEmulation(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::emulation), arg->getValue());
  }

  Config.getTargetOptions().setTriple(triple);
  return true;
}

void GnuLdDriver::ReproduceInterruptHandler() { writeReproduceTar(nullptr); }

bool writeDump(const std::string OutputFile, llvm::StringRef Contents) {
  std::error_code error;
  llvm::raw_fd_ostream *dumpFile =
      new llvm::raw_fd_ostream(OutputFile, error, llvm::sys::fs::OF_None);
  if (error)
    return false;
  *dumpFile << Contents;
  delete dumpFile;
  return true;
}

/// write output files for --reproduce and report any errors
/// Also used as signal handler callback
void GnuLdDriver::writeReproduceTar(void *Cookie) {
  if (!SignalDriver)
    return;
  GnuLdDriver &Driver = *SignalDriver;
  LinkerConfig &Config = Driver.Config;
  eld::Module *ThisModule = Driver.ThisModule;
  eld::OutputTarWriter *outputTar = ThisModule->getOutputTarWriter();
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  bool mappingfile = outputTar->createMappingFile();
  if (!mappingfile)
    DiagEngine->raise(Diag::unable_to_add_ini_hash_entry);
  bool versionfile = outputTar->createVersionFile();
  if (!versionfile)
    DiagEngine->raise(Diag::unable_to_add_version_file)
        << outputTar->getVersionFileName() << outputTar->getTarFileName();
  bool out = outputTar->writeOutput(Config.getOptions().getShowProgressBar());
  if (!out)
    DiagEngine->raise(Diag::unable_to_write_reproduce_tarball);
  if (Config.getOptions().getDumpMappings())
    writeDump(Config.getOptions().getMappingDumpFile(),
              outputTar->getMappings());
}

template <class T>
bool GnuLdDriver::processReproduceOption(
    llvm::opt::InputArgList &Args, eld::OutputTarWriter *OutputTar,
    std::vector<eld::InputAction *> &Actions) {
  // create response string
  llvm::SmallString<0> responseData;
  llvm::raw_svector_ostream os(responseData);
  size_t lastNamespecId = -1;
  size_t lastInputFileId = -1;
  size_t lastScriptId = -1;
  size_t lastJustSymbolsId = -1;

  auto getRewrittenRemappedPath = [&](llvm::StringRef Path) -> std::string {
    if (auto replacement = Config.getOptions().findRemapInput(Path))
      return OutputTar->rewritePath(*replacement);
    return OutputTar->rewritePath(Path);
  };

  auto getRewrittenActionInputPath =
      [&](eld::InputAction::InputActionKind Kind, size_t &LastActionId,
          llvm::StringRef Fallback) -> std::optional<std::string> {
    for (size_t i = LastActionId + 1; i < Actions.size(); ++i) {
      auto action = Actions[i];
      if (action->getInputActionKind() != Kind)
        continue;
      LastActionId = i;
      auto ipt = action->getInput();
      if (!ipt)
        return std::nullopt;
      std::string key = Fallback.str();
      bool HasMappedPath = false;
      if (ipt->getInputFile() && ipt->getInputFile()->hasMappedPath()) {
        key = ipt->getInputFile()->getMappedPath();
        HasMappedPath = true;
      } else if (!ipt->getName().empty()) {
        key = ipt->getName();
      }
      return HasMappedPath ? OutputTar->rewritePath(key)
                           : getRewrittenRemappedPath(key);
    }
    return getRewrittenRemappedPath(Fallback);
  };

  // Capture an input that may not reach normal input processing when an
  // earlier action fails. Avoid replacing entries already registered there.
  // For linker scripts, searchScriptDirs also checks the configured -L paths;
  // other inputs are resolved directly from their command-line path.
  auto captureInput = [&](llvm::StringRef Path, MappingFile::Kind Kind,
                          bool SearchScriptDirs) {
    std::string CapturePath = Path.str();
    if (auto Replacement = Config.getOptions().findRemapInput(CapturePath))
      CapturePath = *Replacement;

    std::string ResolvedPath = Config.applyChroot(Input::expandSysrootMarkers(
        CapturePath, Config.getSearchDirs(), *Config.getDiagEngine()));
    if (!llvm::sys::fs::exists(ResolvedPath) && SearchScriptDirs) {
      if (const eld::sys::fs::Path *Resolved = Config.getSearchDirs().find(
              CapturePath, eld::SearchDirs::SearchInputType::Script))
        ResolvedPath = Resolved->getNativePath();
    }
    if (llvm::sys::fs::exists(ResolvedPath) &&
        !OutputTar->hasInput(CapturePath)) {
      OutputTar->createAndAddFile(CapturePath, ResolvedPath, Kind,
                                  /*isLTOObject=*/false);
    }
  };

  const bool IsWindows = utility::isHostWindows();
  auto serializeResponseArgument = [&](llvm::StringRef Value) {
    if (!Value.empty() &&
        Value.find_first_of(" \t\n\r\v\f\\\"'#") == llvm::StringRef::npos)
      return Value.str();
    return IsWindows ? utility::serializeWindowsResponseFileArgument(Value)
                     : utility::serializeGNUResponseFileArgument(Value);
  };

  // Keep the option spelling and joined/separate form from the parsed
  // argument while replacing its value with the path stored in the tarball.
  auto appendArgWithValue = [&](const llvm::opt::Arg *Arg,
                                llvm::StringRef Value) {
    std::string rendered = Arg->getAsString(Args);
    llvm::StringRef originalValue = Arg->getValue();
    llvm::StringRef renderedRef(rendered);
    if (renderedRef.ends_with(originalValue)) {
      os << renderedRef.drop_back(originalValue.size())
         << serializeResponseArgument(Value) << ' ';
      return;
    }
    os << serializeResponseArgument(Arg->getSpelling()) << ' ';
    os << serializeResponseArgument(Value) << ' ';
  };

  // Preserve unresolved arguments exactly as they appeared on the command
  // line. getAsString() normalizes JoinedOrSeparate options to separate form.
  auto appendOriginalArg = [&](const llvm::opt::Arg *Arg) {
    const llvm::opt::Arg *spelledArg = Arg->getAlias() ? Arg->getAlias() : Arg;
    llvm::StringRef originalSpelling = Args.getArgString(Arg->getIndex());
    os << serializeResponseArgument(originalSpelling) << ' ';
    if (originalSpelling == spelledArg->getSpelling())
      for (const char *value : spelledArg->getValues())
        os << serializeResponseArgument(value) << ' ';
  };
  auto zArgsRange = Args.filtered(T::dash_z);
  auto zArgIt = zArgsRange.begin();

  for (const auto *arg : Args) {
    switch (arg->getOption().getID()) {
    case T::dump_response_file:
    case T::dump_mapping_file:
    case T::reproduce:
    case T::reproduce_on_fail:
    case T::chroot:
    case T::chroot_eq:
    case T::L:
      break;
    case T::l:
    case T::namespec: {
      bool foundAction = false;
      for (size_t i = lastNamespecId + 1; i < Actions.size(); ++i) {
        auto action = Actions[i];
        if (action->getInputActionKind() == eld::InputAction::Namespec) {
          foundAction = true;
          lastNamespecId = i;
          auto ipt = action->getInput();
          // Input activation may have failed before this action was fully
          // resolved. Preserve the original namespec so replay reports the
          // same failure instead of silently dropping the input.
          if (!ipt || !ipt->getInputFile()) {
            appendOriginalArg(arg);
            break;
          }
          // Use the mapped path as the rewrite key. For a namespec input
          // e.g. "-l2", use "2" instead of "lib2.so". This will match the
          // form in the mapping file "2=SharedLibrary/2.<hash>".
          std::string key = ipt->getInputFile()
                                ? ipt->getInputFile()->getMappedPath()
                                : ipt->getName();
          os << serializeResponseArgument(OutputTar->rewritePath(key)) << ' ';
          break;
        }
      }
      if (!foundAction)
        appendOriginalArg(arg);
      break;
    }
    case T::INPUT: {
      captureInput(arg->getValue(), MappingFile::Kind::ObjectFile,
                   /*searchScriptDirs=*/false);
      auto path = getRewrittenActionInputPath(eld::InputAction::InputFile,
                                              lastInputFileId, arg->getValue());
      if (!path)
        return false;
      os << serializeResponseArgument(*path) << ' ';
      break;
    }
    case T::plugin_config: {
      const eld::sys::fs::Path *P = Config.findPluginConfigFile(
          "plugin configuration file", arg->getValue(), "");
      OutputTar->createAndAddConfigFile(arg->getValue(),
                                        P ? P->getFullPath() : "");
      appendArgWithValue(arg, OutputTar->rewritePath(arg->getValue()));
      break;
    }
    case T::output_file:
    case T::Map:
      appendArgWithValue(arg, OutputTar->rewritePath(arg->getValue()));
      break;
    case T::dynamic_list:
      captureInput(arg->getValue(), MappingFile::Kind::DynamicList,
                   /*searchScriptDirs=*/true);
      appendArgWithValue(arg, getRewrittenRemappedPath(arg->getValue()));
      break;
    case T::extern_list:
      captureInput(arg->getValue(), MappingFile::Kind::ExternList,
                   /*searchScriptDirs=*/true);
      appendArgWithValue(arg, getRewrittenRemappedPath(arg->getValue()));
      break;
    case T::version_script:
      captureInput(arg->getValue(), MappingFile::Kind::VersionScript,
                   /*searchScriptDirs=*/true);
      appendArgWithValue(arg, getRewrittenRemappedPath(arg->getValue()));
      break;
    case T::copy_farcalls_from_file:
    case T::no_reuse_trampolines_file:
      captureInput(arg->getValue(), MappingFile::Kind::Other,
                   /*searchScriptDirs=*/false);
      appendArgWithValue(arg, getRewrittenRemappedPath(arg->getValue()));
      break;
    case T::T: {
      captureInput(arg->getValue(), MappingFile::Kind::LinkerScript,
                   /*searchScriptDirs=*/true);
      auto path = getRewrittenActionInputPath(eld::InputAction::Script,
                                              lastScriptId, arg->getValue());
      if (!path)
        return false;
      appendArgWithValue(arg, *path);
      break;
    }
    case T::R: {
      captureInput(arg->getValue(), MappingFile::Kind::ObjectFile,
                   /*searchScriptDirs=*/false);
      auto path = getRewrittenActionInputPath(
          eld::InputAction::JustSymbols, lastJustSymbolsId, arg->getValue());
      if (!path)
        return false;
      appendArgWithValue(arg, *path);
      break;
    }
    case T::remap_inputs:
      appendArgWithValue(arg, arg->getValue());
      break;
    case T::remap_inputs_file: {
      const eld::sys::fs::Path *P = Config.getSearchDirs().findFile(
          "remap input file", arg->getValue(), "");
      OutputTar->createAndAddConfigFile(arg->getValue(),
                                        P ? P->getFullPath() : "");
      appendArgWithValue(arg, OutputTar->rewritePath(arg->getValue()));
      break;
    }
    case T::dash_z: {
      ASSERT(zArgIt != zArgsRange.end(), "Expected valid z argument iterator!");
      appendArgWithValue(arg, (*zArgIt)->getValue());
      ++zArgIt;
      break;
    }
    default: {
      llvm::opt::ArgStringList RenderedArgs;
      const llvm::opt::Arg *RenderArg = arg->getAlias() ? arg->getAlias() : arg;
      RenderArg->render(Args, RenderedArgs);
      for (const char *RenderedArg : RenderedArgs)
        os << serializeResponseArgument(RenderedArg) << ' ';
      break;
    }
    }
  }
  if (!OutputTar->getLTOObjects().empty()) {
    std::string LTOOptions = "--flto-options=lto-output-file=";
    auto &LTOObjects = OutputTar->getLTOObjects();
    for (size_t i = 0; i < LTOObjects.size() - 1; ++i)
      LTOOptions += OutputTar->rewritePath(LTOObjects[i]) + ",";
    LTOOptions += OutputTar->rewritePath(LTOObjects.back());
    os << serializeResponseArgument(LTOOptions) << ' ';
  }
  std::string MappingFileArg = "--mapping-file=";
  MappingFileArg += OutputTar->getMappingFileName();
  os << serializeResponseArgument(MappingFileArg) << ' ';
  os << '\n';
  OutputTar->createResponseFile(responseData.str());
  if (Config.getOptions().getDumpResponse())
    writeDump(Config.getOptions().getResponseDumpFile(), responseData.str());
  return true;
}

template <typename OptTable>
bool GnuLdDriver::processLTOOptions(llvm::lto::Config &Conf,
                                    std::vector<std::string> &LLVMOptions) {
  llvm::opt::InputArgList &Args = Config.getOptions().getParsedArgs();

  // LLVM options will be applied by the caller. Keep the command-line order
  // since multiple options may override one another.
  for (opt::Arg *Arg : Args) {
    if (Arg->getOption().matches(OptTable::plugin_opt_eq_minus))
      LLVMOptions.push_back(std::string("-") + Arg->getValue());
    else if (Arg->getOption().matches(OptTable::mllvm))
      LLVMOptions.push_back(Arg->getValue());
  }

  if (const auto *Arg = Args.getLastArg(OptTable::lto_cs_profile_file))
    Conf.CSIRProfile = Arg->getValue();

  if (Args.hasArg(OptTable::lto_cs_profile_generate))
    Conf.RunCSIRInstr = true;

  if (const auto *Arg = Args.getLastArg(OptTable::dwodir))
    Conf.DwoDir = Arg->getValue();

  if (Args.hasArg(OptTable::lto_emit_llvm))
    RunLTOOnly = true;

  if (Args.hasArg(OptTable::lto_emit_asm)) {
    Conf.CGFileType = CodeGenFileType::AssemblyFile;
    RunLTOOnly = true;
  }

  if (const auto *Arg = Args.getLastArg(OptTable::thinlto_jobs_eq)) {
    llvm::StringRef S = Arg->getValue();
    if (!get_threadpool_strategy(S)) {
      Config.raise(Diag::invalid_value_for_option)
          << Arg->getOption().getPrefixedName() << S;
      return false;
    }
    Config.getOptions().setThinLTOJobs(S);
  }

  if (const auto *Arg = Args.getLastArg(OptTable::lto_obj_path_eq)) {
    Conf.AlwaysEmitRegularLTOObj = true;
    Config.getOptions().setLTOObjPath(Arg->getValue());
  }

  if (const auto *Arg = Args.getLastArg(OptTable::opt_remarks_filename))
    Conf.RemarksFilename = Arg->getValue();

  // Parse remarks hotness threshold. Valid value is either integer or 'auto'.
  if (const auto *Arg =
          Args.getLastArg(OptTable::opt_remarks_hotness_threshold)) {
    llvm::StringRef S = Arg->getValue();
    if (auto resultOrErr = remarks::parseHotnessThresholdOption(S))
      Conf.RemarksHotnessThreshold = *resultOrErr;
    else
      Config.raise(Diag::invalid_value_for_option)
          << Arg->getOption().getPrefixedName() << S;
  }

  if (const auto *Arg = Args.getLastArg(OptTable::opt_remarks_passes))
    Conf.RemarksPasses = Arg->getValue();

  if (const auto *Arg = Args.getLastArg(OptTable::opt_remarks_with_hotness))
    Conf.RemarksWithHotness = true;

  if (const auto *Arg = Args.getLastArg(OptTable::opt_remarks_format))
    Conf.RemarksFormat = Arg->getValue();

  if (const auto *Arg = Args.getLastArg(OptTable::lto_partitions)) {
    llvm::StringRef S = Arg->getValue();
    unsigned Value;
    if (S.getAsInteger(0, Value) || Value == 0) {
      Config.raise(Diag::invalid_value_for_option)
          << Arg->getOption().getPrefixedName() << S;
      return false;
    }
    Config.getOptions().setLTOPartitions(Value);
  }

  if (const auto *Arg = Args.getLastArg(OptTable::lto_sample_profile))
    Conf.SampleProfile = Arg->getValue();

  if (const auto *Arg = Args.getLastArg(OptTable::plugin_opt_stats_file))
    Conf.StatsFile = Arg->getValue();

  if (Args.hasArg(OptTable::lto_debug_pass_manager))
    Conf.DebugPassManager = true;

  if (Args.hasArg(OptTable::disable_verify))
    Conf.DisableVerify = true;

  if (const auto *Arg = Args.getLastArg(OptTable::lto_O)) {
    llvm::StringRef S = Arg->getValue();
    uint64_t Value;
    if (S.getAsInteger(0, Value) || Value > 3) {
      Config.raise(Diag::invalid_value_for_option)
          << Arg->getOption().getPrefixedName() << S;
      return false;
    }

    // This pattern of setting optimization options is based on code in lld
    // createConfig().
    Conf.OptLevel = Value;
    Conf.CGOptLevel =
        static_cast<CodeGenOptLevel>(std::min<uint64_t>(Value, 3));
    Conf.PTO.LoopVectorization = Value > 1;
    Conf.PTO.SLPVectorization = Value > 1;
  }

  return true;
}

void GnuLdDriver::defaultSignalHandler(void *Cookie) {
  if (!SignalDriver)
    return;
  GnuLdDriver &Driver = *SignalDriver;
  LinkerConfig &Config = Driver.Config;
  eld::Module *ThisModule = Driver.ThisModule;
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  bool DiagEngineUsable = true;
  /// If the signal is delivered to the thread that was already
  /// emitting the diagnostic, abort the diagnostic-in-flight.
  /// This is the common case, as we expect the signal to be delivered
  /// due to a crash / assert-failure in the linker. In such cases,
  /// a thread-directed signal is delivered, that is, the signal is
  /// deliverd to the thread that caused the error. The same is true
  /// for both Unix and Windows.
  if (std::this_thread::get_id() == DiagEngine->getThreadID())
    DiagEngine->abortDiagInFlight();
  /// In the cases of process-directed signals, usually
  /// external signals such as ctrl+c or kill command, we do not
  /// know which thread this signal is delivered to. We also
  /// do not know whether any diagnostic is in-flight, or
  /// if the thread that is emitting a diagnostic is in good shape
  /// to reach completion. Without going into OS-level API, we cannot
  /// kill the thread that is emitting diagnostic, if any, because we do
  /// not know which thread might be emitting the diagnostic.
  ///
  /// In this case, we check if the diagnostic engine is still usable,
  /// if it is not usable, then we manually use the error stream to
  /// report further errors. Please note that it would be incredibly
  /// rare for diagnostic engine to not be usable. In the general case,
  /// if thread T1 is emitting diagnostic, and the signal is delivered
  /// to thread T2, then T1 will continue as usual while T2 is running signal
  /// handler, and as such, T1 will free the diagnostic engine lock after
  /// emitting the diagnostic.
  else if (!DiagEngine->isUsable()) {
    DiagEngineUsable = false;
  }

  TextLayoutPrinter *printer = ThisModule->getTextMapPrinter();
  if (printer) {
    printer->printMapFile(*ThisModule);
    // We have to explicitly flush because in the case of crash, objects
    // are not freed, and we write the map-file to disk during destruction.
    printer->flush();
  }

  std::string commandLine = "";
  for (auto arg : Config.getOptions().getArgs()) {
    if (arg) {
      commandLine.append(std::string(arg));
      commandLine.append(" ");
    }
  }
  commandLine.append("--reproduce=default");
  llvm::SmallString<256> outputPath;
  std::error_code EC =
      llvm::sys::fs::createTemporaryFile("reproduce", "sh", outputPath);

  if (EC) {
    if (DiagEngineUsable)
      DiagEngine->raise(Diag::unable_to_create_temporary_file)
          << "reproduce.sh" << EC.message();
    else
      llvm::errs() << "Fatal: Unable to create temporary file reproduce.sh: "
                   << EC.message() << "\n";
    return;
  }

  std::error_code error;
  auto file = std::make_unique<llvm::raw_fd_ostream>(outputPath.str(), error,
                                                     llvm::sys::fs::OF_None);

  if (error) {
    if (DiagEngineUsable)
      DiagEngine->raise(Diag::fatal_unable_to_open_file)
          << outputPath.str() << error.message();
    else
      llvm::errs() << "Fatal: Unable to open temporary file "
                   << outputPath.str() << ": " << error.message() << "\n";
    return;
  }

  bool pluginCrash = false;
  for (eld::Plugin *P : ThisModule->getScript().getPlugins()) {
    if (P->isRunning()) {
      pluginCrash = true;
      if (DiagEngineUsable)
        DiagEngine->raise(Diag::plugin_crash) << P->getName();
      else
        llvm::errs() << "Fatal: !!!PLUGIN CRASHED!!!\nUser specified plugin "
                     << P->getName() << "caused segmentation fault\n";
    }
  }

  if (!pluginCrash) {
    if (DiagEngineUsable)
      DiagEngine->raise(Diag::unexpected_linker_behavior);
    else
      llvm::errs() << "Fatal: !!!UNEXPECTED LINKER BEHAVIOR!!!\n";
  }

  *file << commandLine;
  if (DiagEngineUsable)
    DiagEngine->raise(Diag::linker_crash_use_reproduce) << outputPath.str();
  else
    llvm::errs() << "Fatal: Please rerun link with " << outputPath.str()
                 << " contact support\n";
}

GnuLdDriver *GnuLdDriver::SignalDriver = nullptr;

template <class T>
bool GnuLdDriver::doLink(llvm::opt::InputArgList &Args,
                         std::vector<eld::InputAction *> &Actions) {
  // Bare -v (no real inputs): print the banner and exit immediately.
  if (Args.hasArg(T::v) && !Args.hasArg(T::INPUT)) {
    printVersionInfo();
    return true;
  }

  const eld::Target *ELDTarget = nullptr;
  if (!isDriverFlavorUnknown()) {
    // Get the target specific parser.
    std::string error;
    llvm::Triple Triple = Config.getTargetOptions().getTriple();
    const llvm::Target *LLVMTarget =
        llvm::TargetRegistry::lookupTarget(Triple, error);
    if (!LLVMTarget) {
      Config.raise(Diag::cannot_find_target) << error;
      return false;
    }
    ELDTarget =
        eld::TargetRegistry::lookupTarget(Triple.getArchName(), Triple, error);
    if (!ELDTarget) {
      Config.raise(Diag::cannot_find_target) << error;
      return false;
    }
    // This is needed to make sure for -march aarch64,
    // default triple is not arm--linux-gnu else it will cause issues in LTO
    Config.getTargetOptions().setTriple(Triple);
  }
  eld::LayoutInfo *layoutInfo = nullptr;
  if (!Config.getOptions().getMapFile().empty() ||
      Config.getOptions().getPrintMap() ||
      Config.getOptions().getArchiveMemberReportFile())
    layoutInfo = eld::make<eld::LayoutInfo>(Config);
  ThisModule = eld::make<eld::Module>(DriverScript, Config, layoutInfo);
  SignalDriver = this;

  // Handle Map Style and set default MapStyle
  llvm::ArrayRef<std::string> MapStyles = Config.getOptions().getMapStyle();
  if (MapStyles.size()) {
    Config.getOptions().setDefaultMapStyle(MapStyles[0]);
    if (Config.getOptions().checkAndUpdateMapStyleForPrintMap())
      MapStyles = Config.getOptions().getMapStyle();
    // Create LayoutInfos.
    Config.raise(Diag::mapstyles_used) << llvm::join(MapStyles, ",");
    for (auto &Style : MapStyles) {
      if (!ThisModule->createLayoutPrintersForMapStyle(Style))
        return false; // fail the link
    }
  } else {
    Config.raise(Diag::mapstyles_used)
        << Config.getOptions().getDefaultMapStyle();
    if (!ThisModule->createLayoutPrintersForMapStyle(
            Config.getOptions().getDefaultMapStyle()))
      return false; // fail the link
  }

  bool linkStatus = false;
  {
    // Set up the linker and set the driver
    eld::Linker linker(*ThisModule, Config);
    linker.setLinkerDriver(this);
    // Install default Signal handler
    llvm::sys::AddSignalHandler(defaultSignalHandler, nullptr);
    Config.raise(Diag::default_signal_handler);
    linkStatus = linker.prepare(Actions, ELDTarget);
    // llvm::errs() << "prepare: linkStatus: " << linkStatus << "\n";
    if (!linkStatus || Config.getOptions().getRecordInputFiles())
      handleReproduce<T>(Args, Actions, false);
    if (!isRunLTOOnly()) {
      if (linkStatus)
        linkStatus = linker.link();
      // llvm::errs() << "link: linkStatus: " << linkStatus << "\n";
      linker.printLayout();
      if (Config.getOptions().shouldEmitSymbolResolutionReport())
        linkStatus &= linker.emitSymbolResolutionReport();
    }
    if (!linkStatus || Config.getOptions().getRecordInputFiles())
      handleReproduce<T>(Args, Actions, true);
    if (auto &PluginActLog = ThisModule->getPluginActivityLog()) {
      PluginActLog->print(
          Config.getOptions().getPluginActivityLogFile().value());
    }
    linkStatus &= ThisModule->getPluginManager().callDestroyHook();
    // llvm::errs() << "destroy hook: linkStatus: " << linkStatus << "\n";
    linker.unloadPlugins();
    linkStatus &= emitStats(*ThisModule);
  }
  if (Config.getOptions().getDisplaySummary())
    Config.getDiagEngine()->finalize();
  if (!linkStatus)
    Config.raise(Diag::linking_had_errors) << getOutputFileName();
  eld::freeArena();
  return linkStatus;
}

template <class T>
bool GnuLdDriver::overrideOptions(llvm::opt::InputArgList &Args) {
  return true;
}

template <class T>
bool GnuLdDriver::handleReproduce(llvm::opt::InputArgList &Args,
                                  std::vector<eld::InputAction *> &Actions,
                                  bool WriteFiles) {
  // FIXME: The below should perhaps be an assert?
  if (!Config.getOptions().getRecordInputFiles() &&
      !Config.getOptions().isReproduceOnFail())
    return true;
  // FIXME: Why call processReproduceOption<T>(...) twice? In the second run, we
  // can simply append any LTO objects instead of recomputing the entire thing.
  // call this twice to record information of adding new files to the
  // link
  processReproduceOption<T>(Args, ThisModule->getOutputTarWriter(), Actions);
  // Register signal handlers only once.
  std::call_once(OnceFlag, [&]() {
    llvm::sys::AddSignalHandler(writeReproduceTar, nullptr);
    llvm::sys::SetInterruptFunction(ReproduceInterruptHandler);
    llvm::sys::SetInfoSignalFunction(ReproduceInterruptHandler);
    if (Config.getPrinter()->isVerbose())
      Config.raise(Diag::reproduce_signal_handler);
  });
  // If needed to write files, then write files
  if (WriteFiles) {
    writeReproduceTar(nullptr);
  }
  return true;
}

std::string GnuLdDriver::getDriverFlavorName() const {
  switch (SelectedFlavor) {
  case DriverFlavor::ARM_AArch64:
    return "ARM/AArch64";
  case DriverFlavor::Hexagon:
    return "Hexagon";
  case DriverFlavor::RISCV32_RISCV64:
    return "RISCV32/RISCV64";
  case DriverFlavor::Template:
    return "template";
  case DriverFlavor::x86_64:
    return "x86_64";
  case DriverFlavor::x86_32:
    return "i386";
  case DriverFlavor::Unknown:
    return "Unknown";
  case DriverFlavor::Invalid:
    break;
  }
  llvm_unreachable("Invalid DriverFlavor!");
}

void GnuLdDriver::printRepositoryVersion() const {
  std::string flavorName = getDriverFlavorName();
  if (!flavorName.empty())
    outs() << flavorName << " ";
  outs() << "eld repository revision: " << eld::getELDRepositoryVersion()
         << "\n";
  if (isLLVMRepositoryInfoAvailable())
    outs() << "LLVM repository revision: " << eld::getLLVMRepositoryVersion()
           << "\n";
}

std::vector<const char *> GnuLdDriver::getAllArgs(
    const std::vector<const char *> &Args,
    const std::vector<llvm::StringRef> &ELDFlagsArgs) const {
  std::vector<const char *> allArgs(Args.begin(), Args.end());
  for (llvm::StringRef arg : ELDFlagsArgs)
    allArgs.push_back(arg.data());
  return allArgs;
}

template <class T>
std::optional<int> GnuLdDriver::parseArgs(llvm::ArrayRef<const char *> Args,
                                          llvm::opt::InputArgList &ArgList,
                                          const char *Title) {
  unsigned MissingIndex;
  unsigned MissingCount;
  ArgList = Table->ParseArgs(Args.slice(1), MissingIndex, MissingCount);

  // Help needs plugin discovery, not link-specific option validation. Process
  // only the shared setup needed to discover registered plugin options.
  bool ShowHelp = ArgList.hasArg(T::help);
  bool ShowHidden = ArgList.hasArg(T::help_hidden);
  if (ShowHelp || ShowHidden) {
    if (const auto *Arg = ArgList.getLastArg(T::chroot))
      Config.setChroot(Arg->getValue());
    processSearchDirectories<T>(ArgList);
    processPluginOptions<T>(ArgList);
    return printHelp(Args, Title, !ShowHelp && ShowHidden);
  }

  // Missing values on unrelated linker options must not block a help request.
  if (MissingCount) {
    Config.raise(eld::Diag::error_missing_arg_value)
        << ArgList.getArgString(MissingIndex) << MissingCount;
    return LINK_FAIL;
  }
  return {};
}

int GnuLdDriver::printHelp(llvm::ArrayRef<const char *> Args, const char *Title,
                           bool ShowHidden) {
  auto *HelpModule = eld::make<eld::Module>(DriverScript, Config, nullptr);
  eld::Linker HelpLinker(*HelpModule, Config);
  HelpLinker.setLinkerDriver(this);
  auto &PM = HelpModule->getPluginManager();
  bool Success = HelpModule->readPluginConfig() &&
                 DriverScript.loadUniversalPlugins(*HelpModule);
  if (Success) {
    PM.storeUniversalPlugins();
    Success = PM.callInitHook();
    if (Success) {
      Table->printHelp(outs(), Args[0], Title, ShowHidden,
                       /*ShowAllAliases=*/true);
      bool PrintedHeading = false;
      for (const auto *Plugin : PM.getUniversalPlugins()) {
        for (const auto &Option : Plugin->getPluginCommandLineOptions()) {
          if (!PrintedHeading) {
            outs() << "\nPlugin Command Line Options:\n";
            PrintedHeading = true;
          }
          outs() << "  " << Option.Option;
          if (Option.HasValue)
            outs() << "=<value>";
          outs() << "  " << Plugin->getPluginName();
          if (!Option.HelpText.empty())
            outs() << ": " << Option.HelpText;
          outs() << "\n";
        }
      }
    }
    Success &= PM.callDestroyHook();
  }
  HelpLinker.printLayout();
  HelpLinker.unloadPlugins();
  return Success ? LINK_SUCCESS : LINK_FAIL;
}

int GnuLdDriver::link(llvm::ArrayRef<const char *> Args) {
  LinkerProgramName = llvm::sys::path::filename(Args[0]);
  return link(Args, Driver::getELDFlagsArgs());
}

std::optional<int> GnuLdDriver::parseOptions(ArrayRef<const char *> Args,
                                             llvm::opt::InputArgList &ArgList) {
  Table = eld::make<OPT_GnuLdOptTable>();
  if (auto Ret = parseArgs<OPT_GnuLdOptTable>(Args, ArgList, "RISCV Linker"))
    return Ret;
  if (llvm::opt::Arg *Arg = ArgList.getLastArg(OPT_GnuLdOptTable::v,
                                               OPT_GnuLdOptTable::version)) {
    if (Arg->getOption().matches(OPT_GnuLdOptTable::version)) {
      printVersionInfo();
      return LINK_SUCCESS;
    }
  }
  // --about
  if (ArgList.hasArg(OPT_GnuLdOptTable::about)) {
    printAboutInfo();
    return LINK_SUCCESS;
  }
  // -repository-version
  if (ArgList.hasArg(OPT_GnuLdOptTable::repository_version)) {
    printRepositoryVersion();
    return LINK_SUCCESS;
  }

  Config.getOptions().setUnknownOptions(
      ArgList.getAllArgValues(OPT_GnuLdOptTable::UNKNOWN));
  return {};
}

bool GnuLdDriver::processLTOOptions(llvm::lto::Config &Conf,
                                    std::vector<std::string> &LLVMOptions) {
  return GnuLdDriver::processLTOOptions<OPT_GnuLdOptTable>(Conf, LLVMOptions);
}

std::string GnuLdDriver::getOutputFileName() const {
  std::string FileName = Config.getOptions().outputFileName();
  if (FileName != "/dev/null" && FileName != "NUL")
    FileName = eld::sys::fs::Path(FileName).filename().getNativePath();

  return FileName;
}

// Start the link step.
int GnuLdDriver::link(llvm::ArrayRef<const char *> Args,
                      llvm::ArrayRef<llvm::StringRef> ELDFlagsArgs) {
  std::vector<const char *> allArgs = getAllArgs(Args, ELDFlagsArgs);
  if (!ELDFlagsArgs.empty())
    Config.raise(eld::Diag::note_eld_flags_without_output_name)
        << llvm::join(ELDFlagsArgs, " ");
  Config.getOptions().setArgs(allArgs);

  //===--------------------------------------------------------------------===//
  // Special functions.
  //===--------------------------------------------------------------------===//
  static int StaticSymbol;
  std::string lfile =
      llvm::sys::fs::getMainExecutable(LinkerProgramName.data(), &StaticSymbol);
  SmallString<128> lpath(lfile);
  llvm::sys::path::remove_filename(lpath);
  Config.getOptions().setLinkerPath(std::string(lpath));

  //===--------------------------------------------------------------------===//
  // Begin Link preprocessing
  //===--------------------------------------------------------------------===//
  llvm::opt::InputArgList ArgListLocal;
  if (auto Ret = parseOptions(allArgs, ArgListLocal))
    return *Ret;

  // Save parsed options so they can be accessed later as needed. Right now it's
  // only used for LTO options, but can be expanded to track unused aguments.
  auto &ArgList = Config.getOptions().setParsedArgs(std::move(ArgListLocal));

  if (!processTargetOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;
  if (!processOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;

  if (!ELDFlagsArgs.empty())
    Config.raise(eld::Diag::note_eld_flags)
        << Config.getOptions().outputFileName()
        << llvm::join(ELDFlagsArgs, " ");

  if (!checkOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;
  if (!overrideOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;
  std::vector<eld::InputAction *> Action;
  if (!createInputActions<OPT_GnuLdOptTable>(ArgList, Action))
    return LINK_FAIL;
  if (!doLink<OPT_GnuLdOptTable>(ArgList, Action))
    return LINK_FAIL;
  return LINK_SUCCESS;
}

#ifdef ELD_ENABLE_TARGET_HEXAGON
// Hexagon -- force instantiate
template std::optional<int> GnuLdDriver::parseArgs<OPT_HexagonLinkOptTable>(
    llvm::ArrayRef<const char *>, llvm::opt::InputArgList &, const char *);
template bool GnuLdDriver::checkOptions<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &args) const;
template bool GnuLdDriver::processOptions<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::processTargetOptions<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::createInputActions<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::overrideOptions<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::doLink<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::handleReproduce<OPT_HexagonLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions,
    bool);
template bool GnuLdDriver::processLTOOptions<OPT_HexagonLinkOptTable>(
    llvm::lto::Config &, std::vector<std::string> &);
#endif

#if defined(ELD_ENABLE_TARGET_ARM) || defined(ELD_ENABLE_TARGET_AARCH64)
// ARM -- force instantiate
template std::optional<int> GnuLdDriver::parseArgs<OPT_ARMLinkOptTable>(
    llvm::ArrayRef<const char *>, llvm::opt::InputArgList &, const char *);
template bool GnuLdDriver::checkOptions<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &args) const;
template bool
GnuLdDriver::processOptions<OPT_ARMLinkOptTable>(llvm::opt::InputArgList &args);
template bool GnuLdDriver::processTargetOptions<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::createInputActions<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::overrideOptions<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::doLink<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::handleReproduce<OPT_ARMLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions,
    bool);
template bool
GnuLdDriver::processLTOOptions<OPT_ARMLinkOptTable>(llvm::lto::Config &,
                                                    std::vector<std::string> &);
#endif

#if ELD_ENABLE_TARGET_RISCV
// RISCV -- force instantiate
template std::optional<int> GnuLdDriver::parseArgs<OPT_RISCVLinkOptTable>(
    llvm::ArrayRef<const char *>, llvm::opt::InputArgList &, const char *);
template bool GnuLdDriver::checkOptions<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &args) const;
template bool GnuLdDriver::processOptions<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::processTargetOptions<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::createInputActions<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::overrideOptions<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::doLink<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::handleReproduce<OPT_RISCVLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions,
    bool);
template bool GnuLdDriver::processLTOOptions<OPT_RISCVLinkOptTable>(
    llvm::lto::Config &, std::vector<std::string> &);
#endif

#if ELD_ENABLE_TARGET_TEMPLATE
// Template -- force instantiate
template std::optional<int> GnuLdDriver::parseArgs<OPT_TemplateLinkOptTable>(
    llvm::ArrayRef<const char *>, llvm::opt::InputArgList &, const char *);
template bool GnuLdDriver::checkOptions<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &args) const;
template bool GnuLdDriver::processOptions<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::processTargetOptions<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::createInputActions<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::overrideOptions<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::doLink<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::handleReproduce<OPT_TemplateLinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions,
    bool);
template bool GnuLdDriver::processLTOOptions<OPT_TemplateLinkOptTable>(
    llvm::lto::Config &, std::vector<std::string> &);
#endif

#ifdef ELD_ENABLE_TARGET_X86
// x86_64 -- force instantiate
template std::optional<int> GnuLdDriver::parseArgs<OPT_x86_64LinkOptTable>(
    llvm::ArrayRef<const char *>, llvm::opt::InputArgList &, const char *);
template bool GnuLdDriver::checkOptions<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &args) const;
template bool GnuLdDriver::processOptions<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::processTargetOptions<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::createInputActions<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::overrideOptions<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &args);
template bool GnuLdDriver::doLink<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions);
template bool GnuLdDriver::handleReproduce<OPT_x86_64LinkOptTable>(
    llvm::opt::InputArgList &Args, std::vector<eld::InputAction *> &actions,
    bool);
template bool GnuLdDriver::processLTOOptions<OPT_x86_64LinkOptTable>(
    llvm::lto::Config &, std::vector<std::string> &);
#endif
