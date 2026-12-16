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
    : Config(C), DiagEngine(C.getDiagEngine()), m_Script(DiagEngine),
      m_DriverFlavor(F) {}

GnuLdDriver::~GnuLdDriver() {}

GnuLdDriver *GnuLdDriver::Create(LinkerConfig &C, uint8_t Machine,
                                 bool is64bit) {
  switch (Machine) {
#ifdef ELD_ENABLE_TARGET_HEXAGON
  case llvm::ELF::EM_HEXAGON:
    return HexagonLinkDriver::Create(C, is64bit);
#endif
#if defined(ELD_ENABLE_TARGET_ARM) || defined(ELD_ENABLE_TARGET_AARCH64)
  case llvm::ELF::EM_ARM:
  case llvm::ELF::EM_AARCH64:
    return ARMLinkDriver::Create(C, is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_RISCV
  case llvm::ELF::EM_RISCV:
    return RISCVLinkDriver::Create(C, is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_TEMPLATE
    // case llvm::ELF::EM_TEMPLATE:
    // return TemplateLinkDriver::Create(C, is64bit);
#endif
#ifdef ELD_ENABLE_TARGET_X86
  case llvm::ELF::EM_X86_64:
    return x86_64LinkDriver::Create(C, is64bit);
  case llvm::ELF::EM_386:
    return x86_32LinkDriver::Create(C, is64bit);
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
  std::string File = Config.options().timingStatsFile();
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
  for (const auto &x : m_SupportedTargets)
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
  for (const auto &x : m_SupportedTargets)
    outs() << x << " ";
  outs() << "\n";
}

// Some command line options or some combinations of them are not allowed.
// This function checks for such issues and generate warnings or errors.
template <class T>
bool GnuLdDriver::checkOptions(llvm::opt::InputArgList &Args) const {
  if (!Config.showConflictingOptionsWarnings())
    return true;

  using OptionKey = std::pair<unsigned, StringRef>;
  // Identify an option by its canonical ID and, for options such as -W and
  // -z, its argument value. These StringRefs refer to Args storage or string
  // literals, which both outlive this function's map.
  struct ConflictOption {
    OptionKey Key;
  };
  // Retain the parsed argument so warnings can use its original spelling.
  struct SeenOption {
    unsigned Index;
    const llvm::opt::Arg *Argument;
  };
  // Some conflicts follow command-line order; others have a fixed precedence
  // because one option always disables the other.
  enum class Winner {
    // The option that appears later in the command line wins.
    Last,
    // The second option in the rule wins regardless of command-line order.
    Second,
    // The second option wins when threads are disabled. If threads are
    // enabled, both options remain effective and no warning is issued.
    SecondIfNoThreads,
  };
  // First and Second name the options in a conflict rule. Policy determines
  // which one is reported as effective when both are present.
  struct ConflictRule {
    ConflictOption First;
    ConflictOption Second;
    Winner Policy;
  };

  // Match options identified by their ID alone or by both ID and value.
  auto opt = [](unsigned ID) { return ConflictOption{{ID, ""}}; };
  auto valOpt = [](unsigned ID, StringRef Value) {
    return ConflictOption{{ID, Value}};
  };
  // Use the spelling the user passed for diagnostics. For options with an
  // operand, report only the flag (for example, -T), not its operand. -W and
  // -z use their values as their user-visible suboption names.
  auto getDisplayName = [&](const llvm::opt::Arg *Arg) {
    unsigned ID = Arg->getOption().getUnaliasedOption().getID();
    if (ID == T::W || ID == T::dash_z)
      return StringRef(Arg->getValue());

    const llvm::opt::Arg *OriginalArg = Arg->getAlias();
    StringRef Spelling =
        OriginalArg ? OriginalArg->getSpelling() : Arg->getSpelling();
    if (Spelling.ends_with("="))
      Spelling = Spelling.drop_back();
    return Spelling;
  };

  // Aliases are represented by their canonical option ID. -W and -z share an
  // option ID, so include their argument value in the key.
  std::map<OptionKey, SeenOption> SeenOpts;
  unsigned OptIndex = 0;
  for (llvm::opt::Arg *Arg : Args) {
    unsigned ID = Arg->getOption().getUnaliasedOption().getID();
    StringRef Value;
    if (ID == T::W || ID == T::dash_z)
      Value = Arg->getValue();
    SeenOpts[{ID, Value}] = {OptIndex++, Arg};
  }

  // Each rule declares both the conflicting options and which one wins.
  const ConflictRule ConflictingOpts[] = {
      {opt(T::fatal_warnings), opt(T::no_fatal_warnings), Winner::Last},
      {opt(T::pie), opt(T::no_pie), Winner::Last},
      {opt(T::export_dynamic), opt(T::no_export_dynamic), Winner::Last},
      {opt(T::warn_shared_textrel), opt(T::no_warn_shared_textrel),
       Winner::Last},
      {opt(T::enable_newdtags), opt(T::disable_newdtags), Winner::Last},
      {opt(T::enable_linker_version), opt(T::disable_linker_version),
       Winner::Last},
      {opt(T::record_command_line), opt(T::no_record_command_line),
       Winner::Last},
      {opt(T::warn_mismatch), opt(T::no_warn_mismatch), Winner::Last},
      {opt(T::fat_lto_objects), opt(T::no_fat_lto_objects), Winner::Last},
      {opt(T::align_segments), opt(T::no_align_segments), Winner::Last},
      {opt(T::align_segments), opt(T::omagic), Winner::Second},
      {opt(T::align_segments), opt(T::T), Winner::Second},
      {opt(T::fatal_internal_errors), opt(T::no_fatal_internal_errors),
       Winner::Last},
      {opt(T::gc_sections), opt(T::no_gc_sections), Winner::Last},
      {opt(T::enable_overlap_checks), opt(T::disable_overlap_checks),
       Winner::Last},
      {opt(T::omagic), opt(T::no_omagic), Winner::Last},
      {opt(T::threads), opt(T::no_threads), Winner::Last},
      {opt(T::enable_threads), opt(T::no_threads), Winner::Last},
      {opt(T::enable_threads), opt(T::threads), Winner::Last},
      {opt(T::thread_count), opt(T::no_threads), Winner::SecondIfNoThreads},
      {opt(T::demangle), opt(T::no_demangle), Winner::Last},
      {opt(T::demangle_style), opt(T::demangle), Winner::Last},
      {opt(T::demangle_style), opt(T::no_demangle), Winner::Last},
      {opt(T::emit_relocs), opt(T::no_emit_relocs), Winner::Last},
      {opt(T::emit_relocs_llvm), opt(T::no_emit_relocs), Winner::Last},
      {opt(T::emit_relocs_llvm), opt(T::shared), Winner::Second},
      {opt(T::emit_relocs_llvm), opt(T::pie), Winner::Second},
      {opt(T::emit_relocs_llvm), opt(T::relocatable), Winner::Second},
      {opt(T::emit_relocs), opt(T::emit_relocs_llvm), Winner::Last},
      {opt(T::emit_relocs), opt(T::shared), Winner::Second},
      {opt(T::emit_relocs), opt(T::pie), Winner::Second},
      {opt(T::emit_relocs), opt(T::relocatable), Winner::Second},
      {opt(T::print_icf_sections), opt(T::relocatable), Winner::Second},
      {opt(T::symdef), opt(T::shared), Winner::Second},
      {opt(T::symdef), opt(T::pie), Winner::Second},
      {opt(T::symdef), opt(T::relocatable), Winner::Second},
      {opt(T::symdef_file), opt(T::shared), Winner::Second},
      {opt(T::symdef_file), opt(T::pie), Winner::Second},
      {opt(T::symdef_file), opt(T::relocatable), Winner::Second},
      {opt(T::static_link), opt(T::Bdynamic), Winner::Last},
      {opt(T::static_link), opt(T::dynamic), Winner::Last},
      {opt(T::static_link), opt(T::shared), Winner::Last},
      {opt(T::static_link), opt(T::relocatable), Winner::Last},
      {opt(T::Bdynamic), opt(T::dynamic), Winner::Last},
      {opt(T::Bdynamic), opt(T::shared), Winner::Last},
      {opt(T::Bdynamic), opt(T::relocatable), Winner::Last},
      {opt(T::dynamic), opt(T::shared), Winner::Last},
      {opt(T::dynamic), opt(T::relocatable), Winner::Last},
      {opt(T::shared), opt(T::relocatable), Winner::Last},
      {opt(T::Bsymbolic), opt(T::static_link), Winner::Second},
      {opt(T::Bsymbolic_functions), opt(T::static_link), Winner::Second},
      {valOpt(T::dash_z, "combreloc"), valOpt(T::dash_z, "nocombreloc"),
       Winner::Last},
      {valOpt(T::dash_z, "relro"), valOpt(T::dash_z, "norelro"), Winner::Last},
      {valOpt(T::dash_z, "lazy"), valOpt(T::dash_z, "now"), Winner::Last},
      {valOpt(T::dash_z, "lazy"), opt(T::static_link), Winner::Second},
      {valOpt(T::dash_z, "now"), opt(T::static_link), Winner::Second},
      {valOpt(T::dash_z, "text"), valOpt(T::dash_z, "notext"), Winner::Last},
      {valOpt(T::dash_z, "execstack"), valOpt(T::dash_z, "noexecstack"),
       Winner::Last},
      {valOpt(T::dash_z, "separate-code"), valOpt(T::dash_z, "noseparate-code"),
       Winner::Last},
      {valOpt(T::dash_z, "separate-code"),
       valOpt(T::dash_z, "separate-loadable-segments"), Winner::Last},
      {valOpt(T::dash_z, "noseparate-code"),
       valOpt(T::dash_z, "separate-loadable-segments"), Winner::Last},
      {valOpt(T::W, "linker-script"), valOpt(T::W, "no-linker-script"),
       Winner::Last},
      {valOpt(T::W, "error"), valOpt(T::W, "no-error"), Winner::Last},
      {valOpt(T::W, "attribute-mix"), valOpt(T::W, "no-attribute-mix"),
       Winner::Last},
      {valOpt(T::W, "archive-file"), valOpt(T::W, "no-archive-file"),
       Winner::Last},
      {valOpt(T::W, "linker-script-memory"),
       valOpt(T::W, "no-linker-script-memory"), Winner::Last},
      {valOpt(T::W, "bad-dot-assignments"),
       valOpt(T::W, "no-bad-dot-assignments"), Winner::Last},
      {valOpt(T::W, "whole-archive"), valOpt(T::W, "no-whole-archive"),
       Winner::Last},
      {valOpt(T::W, "osabi"), valOpt(T::W, "no-osabi"), Winner::Last},
      {valOpt(T::W, "conflicting-options"),
       valOpt(T::W, "no-conflicting-options"), Winner::Last},
  };
  for (const ConflictRule &Rule : ConflictingOpts) {
    auto It1 = SeenOpts.find(Rule.First.Key);
    auto It2 = SeenOpts.find(Rule.Second.Key);
    if (It1 == SeenOpts.end() || It2 == SeenOpts.end())
      continue;

    bool FirstWins = false;
    switch (Rule.Policy) {
    case Winner::Last:
      FirstWins = It1->second.Index > It2->second.Index;
      break;
    case Winner::Second:
      break;
    case Winner::SecondIfNoThreads:
      if (Config.options().threadsEnabled())
        continue;
      break;
    }

    const llvm::opt::Arg *EnabledArg =
        FirstWins ? It1->second.Argument : It2->second.Argument;
    const llvm::opt::Arg *DisabledArg =
        FirstWins ? It2->second.Argument : It1->second.Argument;
    StringRef Enabled = getDisplayName(EnabledArg);
    StringRef Disabled = getDisplayName(DisabledArg);
    Config.raise(Diag::warn_incompatible_option) << Disabled << Enabled;
  }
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

uint32_t GnuLdDriver::getUnsignedInteger(llvm::opt::Arg *arg,
                                         uint32_t Default) const {
  uint32_t V = Default;
  if (!arg || !arg->getNumValues())
    return V;
  StringRef S = arg->getValue();
  // getAsInteger returns true to signify the error
  // The string is considered erroneous if empty or if it overflows the type
  // of V.
  if (S.getAsInteger(10, V)) {
    Config.raise(Diag::invalid_value_for_option)
        << arg->getOption().getPrefixedName() << S;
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
    if (!Config.directories().insert(Arg->getValue()))
      Config.raise(Diag::cannot_open_search_dir) << Arg->getValue();
    SearchDirs.push_back(Arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::L), SearchDirs);

  llvm::SmallString<128> CurrentPath;
  llvm::sys::fs::current_path(CurrentPath);
  Config.directories().insert(std::string(CurrentPath));
}

template <class T>
void GnuLdDriver::processPluginOptions(llvm::opt::InputArgList &Args) {
  for (const auto *Arg : Args.filtered(T::plugin_config))
    Config.options().addPluginConfig(Arg->getValue());
  if (Args.hasArg(T::noDefaultPlugins))
    Config.options().setNoDefaultPlugins();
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
  Config.options().setColor(res);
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
    Config.options().setTrace(true);

  // --trace
  for (auto *arg : Args.filtered(T::trace))
    checkAndRaiseTraceDiagEntry(Config.options().setTrace(arg->getValue()));

  // --trace-symbol, -y
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_symbol)) {
    std::string symbolName = std::string(arg->getValue());
    std::string trace = "symbol=" + symbolName;
    checkAndRaiseTraceDiagEntry(Config.options().setTrace(trace.c_str()));
  }

  // --trace-reloc
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_reloc)) {
    std::string symbolName = std::string(arg->getValue());
    std::string trace = "reloc=" + symbolName;
    checkAndRaiseTraceDiagEntry(Config.options().setTrace(trace.c_str()));
  }

  // --trace-lto
  if (Args.hasArg(T::trace_lto)) {
    checkAndRaiseTraceDiagEntry(Config.options().setTrace("lto"));
    Config.addCommandLine(Table->getOptionName(T::trace_lto), true);
  }

  // --trace-merge-strings
  for (llvm::opt::Arg *Arg : Args.filtered(T::trace_merge_strings)) {
    std::string Args = Arg->getValue();
    std::string Trace = "merge-strings=" + Args;
    checkAndRaiseTraceDiagEntry(Config.options().setTrace(Trace.c_str()));
  }

  // --trace-section
  for (llvm::opt::Arg *arg : Args.filtered(T::trace_section)) {
    auto sectionName = std::string(arg->getValue());
    auto trace = "section=" + sectionName;
    checkAndRaiseTraceDiagEntry(Config.options().setTrace(trace.c_str()));
  }

  // --relocation-options
  for (auto *arg : Args.filtered(T::verify_options))
    Config.options().setVerify(arg->getValue());

  // -soname
  if (llvm::opt::Arg *arg = Args.getLastArg(T::soname)) {
    Config.options().setSOName(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::soname), arg->getValue());
  }

  // -rpath
  for (auto *arg : Args.filtered(T::rpath))
    Config.options().getRpathList().push_back(arg->getValue());

  // --script, -T
  if (Args.hasArg(T::T)) {
    // Dont align segments if a linker script is passed.
    Config.options().setAlignSegments(false);
    Config.addCommandLine(Table->getOptionName(T::T), true);
  }

  // --just-symbols, -R
  if (Args.hasArg(T::R))
    Config.addCommandLine(Table->getOptionName(T::R), true);

  for (auto *arg : Args.filtered(T::u))
    Config.options().getUndefSymList().emplace_back(
        eld::make<StrToken>(arg->getValue()));

  // --verbose
  if (Args.hasArg(T::verbose))
    Config.options().setVerbose();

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
    Config.options().setVerbose(verboseLevel);
  }

  // --chroot
  if (llvm::opt::Arg *arg = Args.getLastArg(T::chroot))
    Config.setChroot(arg->getValue());

  // --[no-]fatal-warnings
  Config.options().setFatalWarnings(
      Args.hasFlag(T::fatal_warnings, T::no_fatal_warnings, /*default=*/false));

  // --opt-record-file
  if (Args.hasArg(T::opt_record_file)) {
    Config.options().setLTOOptRemarksFile(true);
    Config.addCommandLine(Table->getOptionName(T::opt_record_file), true);
  }

  // --display-hotness
  std::vector<std::string> remarks;
  for (auto *arg : Args.filtered(T::display_hotness)) {
    Config.options().setLTOOptRemarksDisplayHotness(arg->getValue());
    remarks.push_back(arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::display_hotness), remarks);

  processSearchDirectories<T>(Args);
  processPluginOptions<T>(Args);

  // -pie
  Config.options().setPIE(Args.hasFlag(T::pie, T::no_pie, false));

  // --relax/--no-relax: enable/disable relaxations (disabled by default)
  Config.options().setRelax(
      Args.hasFlag(T::relax, T::no_relax, /*default=*/false));

  // --emit-stats
  if (llvm::opt::Arg *arg = Args.getLastArg(T::emit_timing_stats)) {
    Config.options().setPrintTimingStats();
    Config.options().setTimingStatsFile(arg->getValue());
  }

  // --time-region
  if (llvm::opt::Arg *arg = Args.getLastArg(T::time_region)) {
    Config.options().setPrintTimingStats();
    if (!Config.options().setRequestedTimingRegions(arg->getValue())) {
      Config.raise(Diag::invalid_value_for_option)
          << arg->getOption().getPrefixedName() << arg->getValue();
      return false;
    }
  }

  if (Args.hasArg(T::print_timing_stats))
    Config.options().setPrintTimingStats();

  // -Bsymbolic
  Config.options().setBsymbolic(Args.hasArg(T::Bsymbolic));

  // -Bsymbolic-functions
  if (Args.hasArg(T::Bsymbolic_functions))
    Config.options().setBsymbolicFunctions(true);

  // -Bgroup
  Config.options().setBgroup(Args.hasArg(T::Bgroup));

  // --dynamic-linker
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dynamic_linker))
    Config.options().setDyld(arg->getValue());

  // -init
  if (llvm::opt::Arg *arg = Args.getLastArg(T::init))
    Config.options().setDtInit(arg->getValue());

  // -fini
  if (llvm::opt::Arg *arg = Args.getLastArg(T::fini))
    Config.options().setDtFini(arg->getValue());

  // --allow-multiple-definition
  Config.options().setMulDefs(Args.hasArg(T::allow_multiple_definition));

  // --warn-once
  Config.options().setWarnOnce(Args.hasArg(T::warn_once));

  // --noinhibit-exec
  Config.options().setNoInhibitExec(Args.hasArg(T::noinhibit_exec));

  // --eh-frame-hdr
  if (Args.hasArg(T::eh_frame_hdr))
    Config.options().setEhFrameHdr(true);

  // --sframe-hdr
  if (Args.hasArg(T::sframe_hdr))
    Config.options().setSFrameHdr(true);

  // -s, --strip-debug
  bool hasStripDebug = Args.hasArg(T::strip_debug) || Args.hasArg(T::strip_all);
  Config.options().setStripDebug(hasStripDebug);
  Config.addCommandLine(Table->getOptionName(T::strip_debug), hasStripDebug);

  // --discard-all
  if (Args.hasArg(T::discard_all))
    Config.options().setStripSymbols(eld::GeneralOptions::StripLocals);
  else {
    // --strip-all
    if (Args.hasArg(T::strip_all)) {
      Config.options().setStripSymbols(eld::GeneralOptions::StripAllSymbols);
      Config.addCommandLine(Table->getOptionName(T::strip_all), true);
    } else {
      // --discard-locals
      if (Args.hasArg(T::discard_locals))
        Config.options().setStripSymbols(eld::GeneralOptions::StripTemporaries);
    }
  }

  // --[no-]export-dynamic, -E
  Config.options().setExportDynamic(
      Args.hasFlag(T::export_dynamic, T::no_export_dynamic, /*default=*/false));

  // --export-dynamic-symbol
  for (auto *Arg : Args.filtered(T::export_dynamic_symbol))
    Config.options().getExportDynSymList().emplace_back(
        eld::make<StrToken>(Arg->getValue()));

  // -d, -dc
  Config.options().setDefineCommon(Args.hasArg(T::d));

  // -nostdlib
  Config.options().setNoStdlib(Args.hasArg(T::nostdlib));

  // -M
  if (Args.hasArg(T::MapText))
    Config.options().setPrintMap(true);

  // --hash-style
  if (llvm::opt::Arg *arg = Args.getLastArg(T::hash_style)) {
    Config.options().setHashStyle(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::hash_style), arg->getValue());
  }

  // -Map
  if (llvm::opt::Arg *arg = Args.getLastArg(T::Map)) {
    Config.options().setMapFile(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::Map), arg->getValue());
  }

  // -TrampolineMap
  if (llvm::opt::Arg *arg = Args.getLastArg(T::TrampolineMap)) {
    Config.options().setTrampolineMapFile(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::TrampolineMap),
                          arg->getValue());
  }

  // --flto-use-as
  if (Args.hasArg(T::flto_use_as)) {
    Config.options().setLTOUseAs();
    Config.addCommandLine(Table->getOptionName(T::flto_use_as), true);
  }

  // -color-map
  Config.options().setMapFileWithColor(Args.hasArg(T::color_map));

  // If -M option is used, lets try to use color.
  Config.options().setMapFileWithColor(Args.hasArg(T::PrintMap));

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
    if (!Config.options().setMapStyle(style->getValue())) {
      Config.raise(Diag::invalid_option_mapstyle);
      return false;
    }
  }

  // --cref
  if (Args.getLastArg(T::cref))
    Config.options().setCref();

  // --gc-cref
  if (llvm::opt::Arg *arg = Args.getLastArg(T::gc_cref)) {
    Config.options().setGCCref(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::gc_cref), arg->getValue());
  }

  // --rosegment
  if (!Config.options().rosegment())
    Config.options().setROSegment(Args.hasArg(T::rosegment));

  // --emit-timing-stats-in-output
  if (Args.hasArg(T::emit_timing_stats_in_output))
    Config.options().setInsertTimingStats(true);

  // --error-style=[gnu|llvm]
  if (llvm::opt::Arg *arg = Args.getLastArg(T::error_style)) {
    if (!Config.options().setErrorStyle(arg->getValue())) {
      Config.raise(Diag::invalid_option_error_style);
      return false;
    }
  }

  // --[no-]warn-shared-textrel
  Config.options().setWarnSharedTextrel(Args.hasFlag(
      T::warn_shared_textrel, T::no_warn_shared_textrel, /*default=*/false));

  // --[no-]warn-rwx-segments
  Config.options().setWarnRWXSegments(Args.hasFlag(
      T::warn_rwx_segments, T::no_warn_rwx_segments, /*default=*/true));

  // --warn-common
  if (Args.hasArg(T::warn_common))
    Config.options().setWarnCommon();

  // --enable-new-dtags, --disable-new-dtags
  bool newdtags =
      Args.hasFlag(T::enable_newdtags, T::disable_newdtags, /*default=*/false);
  Config.options().setNewDTags(newdtags);

  // --enable-linker-version / --disable-linker-version
  bool linkerVersion = Args.hasFlag(
      T::enable_linker_version, T::disable_linker_version, /*default=*/false);
  Config.options().setLinkerVersionDirectiveEnabled(linkerVersion);
  if (linkerVersion)
    Config.addCommandLine(Table->getOptionName(T::enable_linker_version), true);
  else
    Config.addCommandLine(Table->getOptionName(T::disable_linker_version),
                          true);

  bool recordCommandLine = Args.hasFlag(
      T::record_command_line, T::no_record_command_line, /*default=*/false);
  Config.options().setRecordCommandLine(recordCommandLine);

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
      Config.options().setEmitGNUCompatRelocs(true);
      Config.addCommandLine(Table->getOptionName(T::emit_relocs), true);
      break;
    }
    case T::no_emit_relocs: {
      emitRelocs = false;
      Config.options().setEmitGNUCompatRelocs(false);
      break;
    }
    default:
      break;
    }
    Config.options().setEmitRelocs(emitRelocs);
  }

  // --no-merge-strings
  Config.options().setMergeStrings(!Args.hasArg(T::no_merge_strings));
  Config.addCommandLine(Table->getOptionName(T::no_merge_strings),
                        Args.hasArg(T::no_merge_strings));

  // --no-merge-constants
  Config.options().setMergeConstants(!Args.hasArg(T::no_merge_constants));
  Config.addCommandLine(Table->getOptionName(T::no_merge_constants),
                        Args.hasArg(T::no_merge_constants));

  // --[no-]warn-mismatch
  // This flag defaults to none so only set it if at least one of the two flags
  // are present.
  if (Args.hasArg(T::warn_mismatch) || Args.hasArg(T::no_warn_mismatch)) {
    Config.options().setWarnMismatch(
        Args.hasFlag(T::warn_mismatch, T::no_warn_mismatch, /*default=*/true));
  }

  // --no-trampolines
  if (Args.hasArg(T::no_trampolines)) {
    Config.options().setNoTrampolines();
    Config.addCommandLine(Table->getOptionName(T::no_trampolines), true);
  }

  // --copy-farcalls-from-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::copy_farcalls_from_file))
    Config.options().setCopyFarCallsFromFile(arg->getValue());

  // --noreuse-trampolines-from-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::no_reuse_trampolines_file))
    Config.options().setNoReuseOfTrampolinesFile(arg->getValue());

  // --force-dynamic
  if (Args.hasArg(T::force_dynamic))
    Config.options().setForceDynamic();

  // -flto
  bool opt_flto = Args.hasArg(T::flto);
  Config.options().setLTO(opt_flto);
  Config.addCommandLine(Table->getOptionName(T::flto), opt_flto);

  // --{no-,}fat-lto-objects / -f{no-,}fat-lto-objects
  bool fatLTOObjects =
      Args.hasFlag(T::fat_lto_objects, T::no_fat_lto_objects, false);
  Config.options().setFatLTOObjects(fatLTOObjects);
  Config.addCommandLine(Table->getOptionName(T::fat_lto_objects),
                        fatLTOObjects);

  // --save-temps
  Config.options().setSaveTemps(Args.hasArg(T::save_temps));

  if (const Arg *arg = Args.getLastArg(T::save_temps_EQ)) {
    Config.options().setSaveTempsDir(arg->getValue());
    Config.options().setSaveTemps(true);
  }

  // --flto-options
  std::vector<std::string> ltoOptions;
  for (auto *arg : Args.filtered(T::flto_options)) {
    Config.options().setLTOOptions(arg->getValue());
    ltoOptions.push_back(arg->getValue());
  }
  Config.addCommandLine(Table->getOptionName(T::flto_options), ltoOptions);

  // --[no-]align-segments
  // This flag sets the same thing as --script, -T, --omagic, -N. Since
  // these flags require alignment to be false, they will take precedence over
  // --align-segments.
  if (Args.hasArg(T::align_segments, T::no_align_segments) &&
      !Args.hasArg(T::T, T::omagic)) {
    bool alignSegments =
        Args.hasFlag(T::align_segments, T::no_align_segments, /*default=*/true);
    Config.options().setAlignSegments(alignSegments);
  }

  bool enableFatalInternalErrors = Args.hasFlag(
      T::fatal_internal_errors, T::no_fatal_internal_errors, /*default=*/false);
  Config.options().setFatalInternalErrors(enableFatalInternalErrors);

  // set up entry point from -e
  if (llvm::opt::Arg *arg = Args.getLastArg(T::entrypoint)) {
    Config.options().setEntry(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::entrypoint), arg->getValue());
  }

  // --wrap
  std::vector<std::string> wrapString;
  for (auto *arg : Args.filtered(T::wrap)) {
    std::string wname = arg->getValue();
    wrapString.push_back(wname);
    // FIXME: No need for string saver here!
    std::string to_wrap_str = eld::Saver.save("__wrap_" + wname).str();
    Config.options().renameMap().insert(std::make_pair(wname, to_wrap_str));

    // add __real_wname -> wname
    std::string from_real_str = eld::Saver.save("__real_" + wname).str();
    // Undefined behavior!
    Config.options().renameMap().insert(std::make_pair(from_real_str, wname));
  } // end of for
  if (Args.hasArg(T::wrap))
    Config.addCommandLine(Table->getOptionName(T::wrap), wrapString);

  // -z option
  for (auto *Arg : Args.filtered(T::dash_z)) {
    StringRef ZOpt = Arg->getValue();
    uint64_t Zval = 0;
    eld::ZOption::ZOptionKind ZKind = eld::ZOption::Unknown;
    if (ZOpt == "combreloc")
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
    else if (ZOpt == "nodefaultlib")
      ZKind = eld::ZOption::NoDefaultLib;
    else if (ZOpt == "relro")
      ZKind = eld::ZOption::Relro;
    else if (ZOpt == "norelro")
      ZKind = eld::ZOption::NoRelro;
    else if (ZOpt == "lazy")
      ZKind = eld::ZOption::Lazy;
    else if (ZOpt == "now")
      ZKind = eld::ZOption::Now;
    else if (ZOpt == "origin")
      ZKind = eld::ZOption::Origin;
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
    if (!Config.options().addZOption(eld::ZOption(ZKind, Zval)))
      Config.raise(Diag::warn_unsupported_option) << "-z " + ZOpt.str();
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
    Config.options().setImageBase(addr);
    Config.options().segmentAddressMap()["text-segment"] = addr;
    if (Config.options().hasMaxPageSize() &&
        (addr % Config.options().maxPageSize()) != 0)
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
    Config.options().addressMap().insert(
        std::make_pair(value.substr(0, pos), addr));
  }

  if (llvm::opt::Arg *arg = Args.getLastArg(T::orphan_handling)) {
    llvm::StringRef value = arg->getValue();
    if (!Config.options().setOrphanHandlingMode(value)) {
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
    Config.options().segmentAddressMap()["bss"] = addr;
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
    Config.options().segmentAddressMap()["data"] = addr;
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
    Config.options().segmentAddressMap()["text"] = addr;
  }

  // --dynamic-list
  for (auto *Arg : Args.filtered(T::dynamic_list))
    Config.options().getDynList().emplace(Arg->getValue());
  if (Config.options().getDynList().size())
    Config.options().setDynamicList();

  // --version-script
  for (auto *Arg : Args.filtered(T::version_script))
    Config.options().getVersionScripts().emplace(Arg->getValue());
  Config.options().setAllowUndefinedVersion(
      Args.hasFlag(T::undefined_version, T::no_undefined_version,
                   /*default=*/true));

  // --default-symver
  if (Args.hasArg(T::default_symver))
    Config.options().setDefaultSymver();

  // --extern-list
  for (auto *Arg : Args.filtered(T::extern_list))
    Config.options().getExternList().emplace(Arg->getValue());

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
    Config.options().getRemapInputs().push_back(std::move(Entry));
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
      Config.options().getRemapInputs().push_back(std::move(Entry));
    }
  }

  // --exclude-lto-filelist
  std::vector<std::string> ltoExcludes;
  std::vector<std::string> ltoincludes;
  if (Config.options().hasLTO()) {
    for (auto *Arg : Args.filtered(T::exclude_lto_filelist)) {
      Config.options().getExcludeLTOFiles().emplace(Arg->getValue());
      ltoExcludes.push_back(Arg->getValue());
    }
  } else {
    // --include-lto-filelist
    for (auto *Arg : Args.filtered(T::include_lto_filelist)) {
      Config.options().getIncludeLTOFiles().emplace(Arg->getValue());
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
      Config.options().excludeLIBS().insert(libs.first.str());
      list = libs.second;
    }
  }

  // --no-verify
  if (Args.hasArg(T::no_verify))
    Config.options().setVerifyLink(false);

  // --allow-incompatible-section-mix
  if (Args.hasArg(T::allow_incompatible_section_mix))
    Config.options().setAllowIncompatibleSectionsMix(true);

  if (llvm::opt::Arg *arg = Args.getLastArg(T::output_file)) {
    std::string outputFileName = arg->getValue();
    Config.options().setOutputFileName(outputFileName);
    Config.addCommandLine(Table->getOptionName(T::output_file),
                          outputFileName.c_str());
    Config.options().setEmitOutputFile(
        !eld::utility::isNullDevice(outputFileName));
  }

  std::string conflictingOption;

  // -shared
  // This must occur after -pie/-no-pie is processed so the PIE mode is set
  // correctly.
  if (Args.getLastArg(T::shared)) {
    Config.options().setShared();
    Config.setCodeGenType(eld::LinkerConfig::DynObj);
    conflictingOption = "shared";
  } else if (Config.options().isPIE()) {
    Config.setCodeGenType(eld::LinkerConfig::DynObj);
    conflictingOption = "pie";
  } else if (Args.getLastArg(T::relocatable)) {
    Config.setCodeGenType(eld::LinkerConfig::Object);
    conflictingOption = "relocatable";
    if (Args.hasArg(T::gc_sections))
      Config.raise(Diag::warn_gc_sections_relocatable);
  } else
    Config.setCodeGenType(eld::LinkerConfig::Exec);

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
  if (Config.codeGenType() != eld::LinkerConfig::Object) {
    // --[no-]gc-sections
    bool enableGC =
        Args.hasFlag(T::gc_sections, T::no_gc_sections, /*default=*/false);
    Config.options().setGCSections(enableGC);
    Config.addCommandLine(Table->getOptionName(T::gc_sections), enableGC);
    // --print-gc-sections
    Config.options().setPrintGCSections(Args.hasArg(T::print_gc_sections));

    if (ParsedICF) {
      Config.options().setICFMode(*ParsedICF);
      Config.addCommandLine(Table->getOptionName(T::icf), ICFArg->getValue());
    }
    Config.options().setPrintICFSections(Args.hasArg(T::print_icf_sections));
  } else {
    // ICF is not supported for partial links.
    if (ParsedICF && *ParsedICF != GeneralOptions::ICFMode::None) {
      Config.raise(Diag::err_icf_relocatable) << ICFArg->getValue();
      return false;
    }
  }

  // Disable emit relocs if -shared/-pie/relocatable
  if (Config.options().emitRelocs() && !conflictingOption.empty()) {
    Config.options().setEmitRelocs(false);
    Config.options().setEmitGNUCompatRelocs(false);
  }

  if ((Config.options().emitRelocs() ||
       Config.codeGenType() == eld::LinkerConfig::Object) &&
      (Config.options().getStripSymbolMode() !=
       eld::GeneralOptions::KeepAllSymbols)) {
    Config.raise(Diag::warn_strip_symbols) << "-emit-relocs/-r";
    Config.options().setStripSymbols(eld::GeneralOptions::KeepAllSymbols);
  }

  //
  // Thread Options.
  //
  if (llvm::opt::Arg *arg =
          Args.getLastArg(T::threads, T::no_threads, T::enable_threads)) {
    switch (arg->getOption().getID()) {
    case T::threads: {
      Config.options().enableThreads();
      Config.addCommandLine(Table->getOptionName(T::threads), true);
      break;
    }
    case T::no_threads: {
      Config.options().disableThreads();
      Config.options().setNumThreads(1);
      Config.addCommandLine(Table->getOptionName(T::threads), false);
      break;
    }
    case T::enable_threads: {
      llvm::StringRef Opt = arg->getValue();
      if (Opt == "all") {
        Config.setGlobalThreadingEnabled();
        Config.options().enableThreads();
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

  if (Config.options().threadsEnabled()) {
    // --thread-count
    int numThreads =
        getInteger(Args, T::thread_count, std::thread::hardware_concurrency());
    Config.options().setNumThreads(numThreads);
    Config.addCommandLine(Table->getOptionName(T::thread_count),
                          std::to_string(numThreads).c_str());
  }

  //
  // SymDef Options.
  //

  // --symdef
  if (Args.getLastArg(T::symdef))
    Config.options().setSymDef();

  // --symdef-file=<file>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::symdef_file))
    Config.options().setSymDefFile(arg->getValue());

  // --symdef-style=<style>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::symdef_style)) {
    if (!Config.options().setSymDefFileStyle(arg->getValue())) {
      Config.raise(Diag::error_invalid_option_symdef_style) << arg->getValue();
      return false;
    }
    Config.setSymDefStyle(Config.options().symDefFileStyle());
  }

  // Disable symdef if -shared/-pie/-relocatable
  if (Config.options().symDef() && !conflictingOption.empty())
    Config.options().setSymDef(false);

  // These options override the object-file undefined policy in argument order.
  Config.options().setNoUndefined(false);
  for (auto *Arg :
       Args.filtered(T::no_undefined, T::dash_z, T::unresolved_symbols)) {
    if (Arg->getOption().matches(T::no_undefined) ||
        (Arg->getOption().matches(T::dash_z) &&
         StringRef(Arg->getValue()) == "defs")) {
      Config.options().setNoUndefined(true);
    } else if (Arg->getOption().matches(T::unresolved_symbols)) {
      if (!Config.options().setUnresolvedSymbolPolicy(Arg->getValue())) {
        errs() << "Invalid value for" << Arg->getOption().getPrefixedName()
               << ": " << Arg->getValue() << "\n";
        return false;
      }
      Config.options().setNoUndefined(false);
    }
  }

  // --demangle-style, --[no-]demangle
  if (llvm::opt::Arg *arg =
          Args.getLastArg(T::demangle_style, T::demangle, T::no_demangle)) {
    switch (arg->getOption().getID()) {
    case T::demangle_style: {
      if (!Config.options().setDemangleStyle(arg->getValue())) {
        errs() << "Invalid value for" << arg->getOption().getPrefixedName()
               << ": " << arg->getValue() << "\n";
        return false;
      }
      break;
    }
    case T::demangle: {
      Config.options().setDemangleStyle("demangle");
      break;
    }
    case T::no_demangle: {
      Config.options().setDemangleStyle("none");
      break;
    }
    default:
      break;
    }
  }

  /// --progress-bar
  if (Args.getLastArg(T::progress_bar))
    Config.options().setShowProgressBar();

  std::optional<std::string> reproduceFileName;
  auto getDefaultReproduceFileName = [&]() -> std::string {
    std::string OutputFileName = Config.options().outputFileName();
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
    Config.options().setRecordInputfiles();
    llvm::StringRef val = arg->getValue();
    reproduceFileName =
        (val == "default") ? getDefaultReproduceFileName() : val.str();
  }

  // --reproduce-compressed
  if (llvm::opt::Arg *arg = Args.getLastArg(T::reproduce_compressed)) {
    Config.options().setRecordInputfiles();
    Config.options().setCompressReproduceTar();
    reproduceFileName = arg->getValue();
  }

  // --reproduce-on-fail <tarfilename>|default
  // Same "default" keyword logic as --reproduce.
  if (llvm::opt::Arg *arg = Args.getLastArg(T::reproduce_on_fail)) {
    Config.options().setReproduceOnFail(true);
    llvm::StringRef val = arg->getValue();
    reproduceFileName =
        (val == "default") ? getDefaultReproduceFileName() : val.str();
  }

  if (reproduceFileName)
    Config.options().setTarFile(*reproduceFileName);

  std::optional<std::string> reproduceInEnvironment =
      llvm::sys::Process::GetEnv("ELD_REPRODUCE_CREATE_TAR");

  if (reproduceInEnvironment && !Config.options().getRecordInputFiles()) {
    Config.options().setRecordInputfiles();
    llvm::SmallString<256> outputPath;
    std::error_code EC =
        llvm::sys::fs::createTemporaryFile("reproduce", "tar", outputPath);
    if (EC) {
      Config.raise(Diag::unable_to_create_temporary_file)
          << "reproduce.tar" << EC.message();
      return false;
    }
    Config.options().setTarFile(outputPath.str().str());
    if (Config.getPrinter()->isVerbose())
      Config.raise(Diag::reproduce_in_env);
  }

  // --mapping-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::mapping_file)) {
    Config.options().setHasMappingFile(true);
    Config.options().setMappingFileName(arg->getValue());
    eld::MappingFileReader reader(arg->getValue());
    if (!reader.readMappingFile(Config))
      Config.raise(Diag::unable_to_find_mapping_file)
          << Config.options().getMappingFileName();
  }

  // --dump-mapping-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dump_mapping_file)) {
    Config.options().setDumpMappings(true);
    Config.options().setMappingDumpFile(arg->getValue());
  }

  // --dump-response-file
  if (llvm::opt::Arg *arg = Args.getLastArg(T::dump_response_file)) {
    Config.options().setDumpResponse(true);
    Config.options().setResponseDumpFile(arg->getValue());
  }

  // --summary
  if (Args.getLastArg(T::summary))
    Config.options().setDisplaySummary();

  // --allow-bss-conversion
  if (Args.hasArg(T::allow_bss_conversion))
    Config.options().setAllowBSSConversion(true);

  // --no-dynamic-linker
  if (Args.hasArg(T::no_dynamic_linker))
    Config.options().setHasDynamicLinker(false);

  // --unique-output-sections
  if (Args.hasArg(T::unique_output_sections)) {
    if (Config.isLinkPartial())
      Config.options().setEmitUniqueOutputSections(true);
    else
      Config.raise(Diag::unique_output_sections_unsupported);
  }

  // --global-merge-non-alloc-strings
  if (Args.hasArg(T::global_merge_non_alloc_strings))
    Config.options().enableGlobalStringMerge();

  // --trace-linker-script
  if (Args.hasArg(T::trace_linker_script))
    checkAndRaiseTraceDiagEntry(Config.options().setTrace("linker-script"));

  // -Wall support
  for (auto *Arg : Args.filtered(T::W)) {
    Config.setWarningOption(Arg->getValue());
  }

  if (Args.hasArg(T::use_old_style_trampoline_name))
    Config.setUseOldStyleTrampolineName(true);

  // --[no-]check-sections
  if (Args.hasFlag(T::enable_overlap_checks, T::disable_overlap_checks,
                   /*default=*/true))
    Config.options().setEnableCheckSectionOverlaps();
  else
    Config.options().setDisableCheckSectionOverlaps();

  if (Args.hasArg(T::thin_archive_rule_matching_compatibility))
    Config.options().setThinArchiveRuleMatchingCompatibility();

  // --sort-common
  if (Args.hasArg(T::sort_common))
    Config.options().setSortCommon();

  // --sort-common=ascending/descending
  if (llvm::opt::Arg *arg = Args.getLastArg(T::sort_common_val)) {
    if (!Config.options().setSortCommon(arg->getValue())) {
      Config.raise(Diag::invalid_option) << arg->getValue() << "sort-common";
      return false;
    }
  }

  // --sort-section=alignment/name
  if (llvm::opt::Arg *arg = Args.getLastArg(T::sort_section)) {
    if (!Config.options().setSortSection(arg->getValue())) {
      Config.raise(Diag::invalid_option) << arg->getValue() << "sort-section";
      return false;
    }
  }

  // --print-memory-usage
  Config.options().setShowPrintMemoryUsage(Args.hasArg(T::print_memory_usage));

  if (Args.hasArg(T::build_id))
    Config.options().setDefaultBuildID();

  if (auto *Arg = Args.getLastArg(T::build_id_val))
    Config.options().setBuildIDValue(Arg->getValue());

  // --ignore-unknown-opts
  if (Args.hasArg(T::ignore_unknown_opts))
    Config.options().setIgnoreUnknownOptions();

  // --[no-]omagic, -N
  bool omagic = Args.hasFlag(T::omagic, T::no_omagic, /*default=*/false);
  Config.options().setOMagic(omagic);
  if (omagic)
    Config.options().setAlignSegments(false);

  // --plugin-activity-file=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::PluginActivityFile)) {
    Config.options().setPluginActivityLogFile(A->getValue());
  }

  // --archive-member-report=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::ArchiveMemberReportFile)) {
    Config.options().setArchiveMemberReportFile(A->getValue());
  }

  // --emit-symbol-resolution-report=<file>
  if (llvm::opt::Arg *A = Args.getLastArg(T::SymbolResolutionReportFile)) {
    Config.options().setSymbolResolutionReportFile(A->getValue());
  }

  if (Args.hasArg(T::use_old_rule_matching))
    Config.options().setUseOldRuleMatching(true);

  Config.options().setUnknownOptions(Args.getAllArgValues(T::UNKNOWN));
  return true;
}

template <class T>
bool GnuLdDriver::createInputActions(llvm::opt::InputArgList &Args,
                                     std::vector<eld::InputAction *> &actions) {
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
      Config.options().getScriptList().push_back(arg->getValue());
      actions.push_back(eld::make<eld::ScriptAction>(
          arg->getValue(), eld::ScriptFile::LDScript, Config,
          Config.getPrinter()));
      ++input_num;
    } break;

    case T::R: {
      Config.options().getScriptList().push_back(arg->getValue());
      actions.push_back(eld::make<eld::JustSymbolsAction>(
          arg->getValue(), Config, Config.getPrinter()));
      ++input_num;
    } break;

    // --defsym=symbol=expr
    case T::defsym: {
      actions.push_back(
          eld::make<eld::DefSymAction>(arg->getValue(), Config.getPrinter()));
    } break;

    // -l namespec
    case T::l:
    case T::namespec: {
      actions.push_back(
          eld::make<eld::NamespecAction>(arg->getValue(), Config.getPrinter()));
      ++input_num;
    } break;

    // --whole-archive
    case T::whole_archive:
      actions.push_back(
          eld::make<eld::WholeArchiveAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::whole_archive), true);
      break;

    // --no-whole-archive
    case T::no_whole_archive:
      actions.push_back(
          eld::make<eld::NoWholeArchiveAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::whole_archive), false);
      break;

    // --as-needed
    case T::as_needed:
      actions.push_back(eld::make<eld::AsNeededAction>(Config.getPrinter()));
      break;

    // --no-as-needed
    case T::no_as_needed:
      actions.push_back(eld::make<eld::NoAsNeededAction>(Config.getPrinter()));
      break;

    // --push-state
    case T::push_state:
      actions.push_back(eld::make<eld::PushStateAction>(Config.getPrinter()));
      break;

    // --pop-state
    case T::pop_state:
      actions.push_back(eld::make<eld::PopStateAction>(Config.getPrinter()));
      break;

    // FIXME: Shouldn't we also add -call_shared here?
    // -Bdynamic
    case T::Bdynamic:
    case T::dynamic:
      actions.push_back(eld::make<eld::BDynamicAction>(Config.getPrinter()));
      break;

    // FIXME: Shouldn't we also add -dn, -non_shared and -Bstatic here?
    // -Bstatic
    case T::static_link:
      actions.push_back(eld::make<eld::BStaticAction>(Config.getPrinter()));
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
      actions.push_back(eld::make<eld::StartGroupAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::start_group), true);
    } break;

    // --end-group
    case T::end_group: {
      --GroupMatchCount;
      actions.push_back(eld::make<eld::EndGroupAction>(Config.getPrinter()));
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
      actions.push_back(eld::make<eld::StartLibAction>(Config.getPrinter(),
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
      actions.push_back(
          eld::make<eld::StartLibAction>(Config.getPrinter(), /*IsThin=*/true));
      Config.addCommandLine(Table->getOptionName(T::start_lib_thin), true);
    } break;

    // --end-lib
    case T::end_lib: {
      --LibMatchCount;
      actions.push_back(eld::make<eld::EndLibAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::end_lib), true);
    } break;

    // --end-lib-thin
    case T::end_lib_thin: {
      --LibMatchCount;
      actions.push_back(eld::make<eld::EndLibAction>(Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::end_lib_thin), true);
    } break;

    case T::input_format: {
      actions.push_back(eld::make<eld::InputFormatAction>(arg->getValue(),
                                                          Config.getPrinter()));
      Config.addCommandLine(Table->getOptionName(T::input_format), true);
    } break;

    case T::INPUT: {
      // Only inputs originating from replay response expansion should be
      // treated as replay-backed. User positional inputs after --replay remain
      // regular filesystem inputs.
      if (HasReplayInputRange && arg->getIndex() > ReplayBeginIndex &&
          arg->getIndex() < ReplayEndIndex) {
        actions.push_back(eld::make<eld::ReplayInputFileAction>(
            arg->getValue(), Config.getPrinter()));
      } else {
        actions.push_back(eld::make<eld::InputFileAction>(arg->getValue(),
                                                          Config.getPrinter()));
      }
      ++input_num;
    } break;

    // -v prints the version banner and lets linking continue. Unlike
    // --version, -v only short-circuits when there are no real inputs.
    case T::v: {
      actions.push_back(eld::make<eld::VersionAction>(m_SupportedTargets,
                                                      Config.getPrinter()));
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
    if (!Config.targets().hasTriple())
      triple.setTriple(llvm::sys::getDefaultTargetTriple());
    else
      triple = Config.targets().triple();
  }

  // -march=value
  std::string march;
  if (llvm::opt::Arg *arg = Args.getLastArg(T::march)) {
    march = arg->getValue();
    if (!march.empty()) {
      marchPos = arg->getIndex();
      march = parseMarchShortName(march);
    }
    Config.targets().setArch(march);
    Config.addCommandLine(Table->getOptionName(T::march), arg->getValue());
  }

  if ((marchPos == -1) && (mtriplePos == -1)) {
    std::string MArch = Config.targets().getArch();
    if (MArch != triple.getArchTypeName(triple.getArch()))
      triple.setTriple(MArch);
  } else if ((marchPos != -1) && mtriplePos == -1) {
    // If a triple is not passed in the command line, lets infer the triple from
    // march only if the architecture from the triple is not the same as
    // march.
    if (march != triple.getArchTypeName(triple.getArch()))
      triple.setTriple(march);
  } else if (marchPos > mtriplePos) {
    triple.setTriple(march);
  } else if (mtriplePos > marchPos) {
    Config.targets().setArch(triple.getArchTypeName(triple.getArch()).str());
  }

  if (llvm::opt::Arg *arg = Args.getLastArg(T::mcpu))
    Config.targets().setTargetCPU(arg->getValue());

  // --mabi=value
  if (llvm::opt::Arg *arg = Args.getLastArg(T::mabi)) {
    llvm::StringRef abi(arg->getValue());
    if (abi.size()) {
      Config.options().setABIstring(arg->getValue());
      Config.options().setValidateArchOptions();
      Config.addCommandLine(Table->getOptionName(T::mabi), arg->getValue());
    }
  }

  // -m <emulation>
  if (llvm::opt::Arg *arg = Args.getLastArg(T::emulation)) {
    Config.options().setEmulation(arg->getValue());
    Config.addCommandLine(Table->getOptionName(T::emulation), arg->getValue());
  }

  Config.targets().setTriple(triple);
  return true;
}

void GnuLdDriver::ReproduceInterruptHandler() { writeReproduceTar(nullptr); }

bool writeDump(const std::string outputFile, llvm::StringRef contents) {
  std::error_code error;
  llvm::raw_fd_ostream *dumpFile =
      new llvm::raw_fd_ostream(outputFile, error, llvm::sys::fs::OF_None);
  if (error)
    return false;
  *dumpFile << contents;
  delete dumpFile;
  return true;
}

/// write output files for --reproduce and report any errors
/// Also used as signal handler callback
void GnuLdDriver::writeReproduceTar(void *cookie) {
  eld::OutputTarWriter *outputTar = ThisModule->getOutputTarWriter();
  DiagnosticEngine *DiagEngine = ThisModule->getConfig().getDiagEngine();
  bool mappingfile = outputTar->createMappingFile();
  if (!mappingfile)
    DiagEngine->raise(Diag::unable_to_add_ini_hash_entry);
  bool versionfile = outputTar->createVersionFile();
  if (!versionfile)
    DiagEngine->raise(Diag::unable_to_add_version_file)
        << outputTar->getVersionFileName() << outputTar->getTarFileName();
  bool out = outputTar->writeOutput(
      ThisModule->getConfig().options().showProgressBar());
  if (!out)
    DiagEngine->raise(Diag::unable_to_write_reproduce_tarball);
  if (ThisModule->getConfig().options().getDumpMappings())
    writeDump(ThisModule->getConfig().options().getMappingDumpFile(),
              outputTar->getMappings());
}

template <class T>
bool GnuLdDriver::processReproduceOption(
    llvm::opt::InputArgList &Args, eld::OutputTarWriter *outputTar,
    std::vector<eld::InputAction *> &actions) {
  // create response string
  llvm::SmallString<0> responseData;
  llvm::raw_svector_ostream os(responseData);
  size_t lastNamespecId = -1;
  size_t lastInputFileId = -1;
  size_t lastScriptId = -1;
  size_t lastJustSymbolsId = -1;

  auto getRewrittenRemappedPath = [&](llvm::StringRef path) -> std::string {
    if (auto replacement = Config.options().findRemapInput(path))
      return outputTar->rewritePath(*replacement);
    return outputTar->rewritePath(path);
  };

  auto getRewrittenActionInputPath =
      [&](eld::InputAction::InputActionKind kind, size_t &lastActionId,
          llvm::StringRef fallback) -> std::optional<std::string> {
    for (size_t i = lastActionId + 1; i < actions.size(); ++i) {
      auto action = actions[i];
      if (action->getInputActionKind() != kind)
        continue;
      lastActionId = i;
      auto ipt = action->getInput();
      if (!ipt)
        return std::nullopt;
      std::string key = fallback.str();
      bool HasMappedPath = false;
      if (ipt->getInputFile() && ipt->getInputFile()->hasMappedPath()) {
        key = ipt->getInputFile()->getMappedPath();
        HasMappedPath = true;
      } else if (!ipt->getName().empty()) {
        key = ipt->getName();
      }
      return HasMappedPath ? outputTar->rewritePath(key)
                           : getRewrittenRemappedPath(key);
    }
    return getRewrittenRemappedPath(fallback);
  };

  // Capture an input that may not reach normal input processing when an
  // earlier action fails. Avoid replacing entries already registered there.
  // For linker scripts, searchScriptDirs also checks the configured -L paths;
  // other inputs are resolved directly from their command-line path.
  auto captureInput = [&](llvm::StringRef path, MappingFile::Kind kind,
                          bool searchScriptDirs) {
    std::string CapturePath = path.str();
    if (auto Replacement = Config.options().findRemapInput(CapturePath))
      CapturePath = *Replacement;

    std::string ResolvedPath = Config.applyChroot(Input::expandSysrootMarkers(
        CapturePath, Config.directories(), *Config.getDiagEngine()));
    if (!llvm::sys::fs::exists(ResolvedPath) && searchScriptDirs) {
      if (const eld::sys::fs::Path *Resolved = Config.directories().find(
              CapturePath, eld::SearchDirs::SearchInputType::Script))
        ResolvedPath = Resolved->native();
    }
    if (llvm::sys::fs::exists(ResolvedPath) &&
        !outputTar->hasInput(CapturePath)) {
      outputTar->createAndAddFile(CapturePath, ResolvedPath, kind,
                                  /*isLTOObject=*/false);
    }
  };

  const bool IsWindows = utility::isHostWindows();
  auto serializeResponseArgument = [&](llvm::StringRef value) {
    if (!value.empty() &&
        value.find_first_of(" \t\n\r\v\f\\\"'#") == llvm::StringRef::npos)
      return value.str();
    return IsWindows ? utility::serializeWindowsResponseFileArgument(value)
                     : utility::serializeGNUResponseFileArgument(value);
  };

  // Keep the option spelling and joined/separate form from the parsed
  // argument while replacing its value with the path stored in the tarball.
  auto appendArgWithValue = [&](const llvm::opt::Arg *arg,
                                llvm::StringRef value) {
    std::string rendered = arg->getAsString(Args);
    llvm::StringRef originalValue = arg->getValue();
    llvm::StringRef renderedRef(rendered);
    if (renderedRef.ends_with(originalValue)) {
      os << renderedRef.drop_back(originalValue.size())
         << serializeResponseArgument(value) << ' ';
      return;
    }
    os << serializeResponseArgument(arg->getSpelling()) << ' ';
    os << serializeResponseArgument(value) << ' ';
  };

  // Preserve unresolved arguments exactly as they appeared on the command
  // line. getAsString() normalizes JoinedOrSeparate options to separate form.
  auto appendOriginalArg = [&](const llvm::opt::Arg *arg) {
    const llvm::opt::Arg *spelledArg = arg->getAlias() ? arg->getAlias() : arg;
    llvm::StringRef originalSpelling = Args.getArgString(arg->getIndex());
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
      for (size_t i = lastNamespecId + 1; i < actions.size(); ++i) {
        auto action = actions[i];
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
          os << serializeResponseArgument(outputTar->rewritePath(key)) << ' ';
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
      outputTar->createAndAddConfigFile(arg->getValue(),
                                        P ? P->getFullPath() : "");
      appendArgWithValue(arg, outputTar->rewritePath(arg->getValue()));
      break;
    }
    case T::output_file:
    case T::Map:
      appendArgWithValue(arg, outputTar->rewritePath(arg->getValue()));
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
      const eld::sys::fs::Path *P = Config.directories().findFile(
          "remap input file", arg->getValue(), "");
      outputTar->createAndAddConfigFile(arg->getValue(),
                                        P ? P->getFullPath() : "");
      appendArgWithValue(arg, outputTar->rewritePath(arg->getValue()));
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
  if (!outputTar->getLTOObjects().empty()) {
    std::string LTOOptions = "--flto-options=lto-output-file=";
    auto &LTOObjects = outputTar->getLTOObjects();
    for (size_t i = 0; i < LTOObjects.size() - 1; ++i)
      LTOOptions += outputTar->rewritePath(LTOObjects[i]) + ",";
    LTOOptions += outputTar->rewritePath(LTOObjects.back());
    os << serializeResponseArgument(LTOOptions) << ' ';
  }
  std::string MappingFileArg = "--mapping-file=";
  MappingFileArg += outputTar->getMappingFileName();
  os << serializeResponseArgument(MappingFileArg) << ' ';
  os << '\n';
  outputTar->createResponseFile(responseData.str());
  if (Config.options().getDumpResponse())
    writeDump(Config.options().getResponseDumpFile(), responseData.str());
  return true;
}

template <typename OptTable>
bool GnuLdDriver::processLTOOptions(llvm::lto::Config &Conf,
                                    std::vector<std::string> &LLVMOptions) {
  llvm::opt::InputArgList &Args = Config.options().parsedArgs();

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
    m_RunLTOOnly = true;

  if (Args.hasArg(OptTable::lto_emit_asm)) {
    Conf.CGFileType = CodeGenFileType::AssemblyFile;
    m_RunLTOOnly = true;
  }

  if (const auto *Arg = Args.getLastArg(OptTable::thinlto_jobs_eq)) {
    llvm::StringRef S = Arg->getValue();
    if (!get_threadpool_strategy(S)) {
      Config.raise(Diag::invalid_value_for_option)
          << Arg->getOption().getPrefixedName() << S;
      return false;
    }
    Config.options().setThinLTOJobs(S);
  }

  if (const auto *Arg = Args.getLastArg(OptTable::lto_obj_path_eq)) {
    Conf.AlwaysEmitRegularLTOObj = true;
    Config.options().setLTOObjPath(Arg->getValue());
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
    Config.options().setLTOPartitions(Value);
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

void GnuLdDriver::defaultSignalHandler(void *cookie) {
  DiagnosticEngine *DiagEngine = ThisModule->getConfig().getDiagEngine();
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
  for (auto arg : ThisModule->getConfig().options().args()) {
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

eld::Module *GnuLdDriver::ThisModule = nullptr;

template <class T>
bool GnuLdDriver::doLink(llvm::opt::InputArgList &Args,
                         std::vector<eld::InputAction *> &actions) {
  // Bare -v (no real inputs): print the banner and exit immediately.
  if (Args.hasArg(T::v) && !Args.hasArg(T::INPUT)) {
    printVersionInfo();
    return true;
  }

  const eld::Target *ELDTarget = nullptr;
  if (!isDriverFlavorUnknown()) {
    // Get the target specific parser.
    std::string error;
    llvm::Triple Triple = Config.targets().triple();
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
    Config.targets().setTriple(Triple);
  }
  eld::LayoutInfo *layoutInfo = nullptr;
  if (!Config.options().layoutFile().empty() || Config.options().printMap() ||
      Config.options().getArchiveMemberReportFile())
    layoutInfo = eld::make<eld::LayoutInfo>(Config);
  ThisModule = eld::make<eld::Module>(m_Script, Config, layoutInfo);

  // Handle Map Style and set default MapStyle
  llvm::ArrayRef<std::string> MapStyles = Config.options().mapStyle();
  if (MapStyles.size()) {
    Config.options().setDefaultMapStyle(MapStyles[0]);
    if (Config.options().checkAndUpdateMapStyleForPrintMap())
      MapStyles = Config.options().mapStyle();
    // Create LayoutInfos.
    Config.raise(Diag::mapstyles_used) << llvm::join(MapStyles, ",");
    for (auto &Style : MapStyles) {
      if (!ThisModule->createLayoutPrintersForMapStyle(Style))
        return false; // fail the link
    }
  } else {
    Config.raise(Diag::mapstyles_used) << Config.options().getDefaultMapStyle();
    if (!ThisModule->createLayoutPrintersForMapStyle(
            Config.options().getDefaultMapStyle()))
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
    linkStatus = linker.prepare(actions, ELDTarget);
    // llvm::errs() << "prepare: linkStatus: " << linkStatus << "\n";
    if (!linkStatus || Config.options().getRecordInputFiles())
      handleReproduce<T>(Args, actions, false);
    if (!isRunLTOOnly()) {
      if (linkStatus)
        linkStatus = linker.link();
      // llvm::errs() << "link: linkStatus: " << linkStatus << "\n";
      linker.printLayout();
      if (Config.options().shouldEmitSymbolResolutionReport())
        linkStatus &= linker.emitSymbolResolutionReport();
    }
    if (!linkStatus || Config.options().getRecordInputFiles())
      handleReproduce<T>(Args, actions, true);
    if (auto &PluginActLog = ThisModule->getPluginActivityLog()) {
      PluginActLog->print(Config.options().getPluginActivityLogFile().value());
    }
    linkStatus &= ThisModule->getPluginManager().callDestroyHook();
    // llvm::errs() << "destroy hook: linkStatus: " << linkStatus << "\n";
    linker.unloadPlugins();
    linkStatus &= emitStats(*ThisModule);
  }
  if (Config.options().displaySummary())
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
                                  std::vector<eld::InputAction *> &actions,
                                  bool writeFiles) {
  // FIXME: The below should perhaps be an assert?
  if (!Config.options().getRecordInputFiles() &&
      !Config.options().isReproduceOnFail())
    return true;
  // FIXME: Why call processReproduceOption<T>(...) twice? In the second run, we
  // can simply append any LTO objects instead of recomputing the entire thing.
  // call this twice to record information of adding new files to the
  // link
  processReproduceOption<T>(Args, ThisModule->getOutputTarWriter(), actions);
  // Register signal handlers only once.
  std::call_once(once_flag, [&]() {
    llvm::sys::AddSignalHandler(writeReproduceTar, nullptr);
    llvm::sys::SetInterruptFunction(ReproduceInterruptHandler);
    llvm::sys::SetInfoSignalFunction(ReproduceInterruptHandler);
    if (Config.getPrinter()->isVerbose())
      Config.raise(Diag::reproduce_signal_handler);
  });
  // If needed to write files, then write files
  if (writeFiles) {
    writeReproduceTar(nullptr);
  }
  return true;
}

std::string GnuLdDriver::getDriverFlavorName() const {
  switch (m_DriverFlavor) {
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
    const std::vector<const char *> &args,
    const std::vector<llvm::StringRef> &ELDFlagsArgs) const {
  std::vector<const char *> allArgs(args.begin(), args.end());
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
  auto *HelpModule = eld::make<eld::Module>(m_Script, Config, nullptr);
  eld::Linker HelpLinker(*HelpModule, Config);
  HelpLinker.setLinkerDriver(this);
  auto &PM = HelpModule->getPluginManager();
  bool Success = HelpModule->readPluginConfig() &&
                 m_Script.loadUniversalPlugins(*HelpModule);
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
          outs() << "  " << Plugin->getPluginName() << "\n";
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

  Config.options().setUnknownOptions(
      ArgList.getAllArgValues(OPT_GnuLdOptTable::UNKNOWN));
  return {};
}

bool GnuLdDriver::processLTOOptions(llvm::lto::Config &Conf,
                                    std::vector<std::string> &LLVMOptions) {
  return GnuLdDriver::processLTOOptions<OPT_GnuLdOptTable>(Conf, LLVMOptions);
}

std::string GnuLdDriver::getOutputFileName() const {
  std::string FileName = Config.options().outputFileName();
  if (FileName != "/dev/null" && FileName != "NUL")
    FileName = eld::sys::fs::Path(FileName).filename().native();

  return FileName;
}

// Start the link step.
int GnuLdDriver::link(llvm::ArrayRef<const char *> Args,
                      llvm::ArrayRef<llvm::StringRef> ELDFlagsArgs) {
  std::vector<const char *> allArgs = getAllArgs(Args, ELDFlagsArgs);
  if (!ELDFlagsArgs.empty())
    Config.raise(eld::Diag::note_eld_flags_without_output_name)
        << llvm::join(ELDFlagsArgs, " ");
  Config.options().setArgs(allArgs);

  //===--------------------------------------------------------------------===//
  // Special functions.
  //===--------------------------------------------------------------------===//
  static int StaticSymbol;
  std::string lfile =
      llvm::sys::fs::getMainExecutable(LinkerProgramName.data(), &StaticSymbol);
  SmallString<128> lpath(lfile);
  llvm::sys::path::remove_filename(lpath);
  Config.options().setLinkerPath(std::string(lpath));

  //===--------------------------------------------------------------------===//
  // Begin Link preprocessing
  //===--------------------------------------------------------------------===//
  llvm::opt::InputArgList ArgListLocal;
  if (auto Ret = parseOptions(allArgs, ArgListLocal))
    return *Ret;

  // Save parsed options so they can be accessed later as needed. Right now it's
  // only used for LTO options, but can be expanded to track unused aguments.
  auto &ArgList = Config.options().setParsedArgs(std::move(ArgListLocal));

  if (!processTargetOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;
  if (!processOptions<OPT_GnuLdOptTable>(ArgList))
    return LINK_FAIL;

  if (!ELDFlagsArgs.empty())
    Config.raise(eld::Diag::note_eld_flags)
        << Config.options().outputFileName() << llvm::join(ELDFlagsArgs, " ");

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
