//===- HexagonInfo.cpp-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "HexagonInfo.h"
#include "eld/Config/Config.h"
#include "eld/Core/Module.h"
#include "eld/Support/MsgHandling.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/BinaryFormat/ELF.h"

using namespace eld;

enum CompatibilityAction {
  NS = 1, // unsupported ISA
  WA = 2, // warn we are mixing two compatible ISA
  OK = 3, // ISA match, so nothing wrong
  ER = 4  // mixing erroneous ISA
};

// We treat mixing V71t objects with non-v71t inputs as a warning; all other
// combinations are considered fully compatible.
static CompatibilityAction getCompatibilityAction(uint32_t A, uint32_t B) {
  if (A == B)
    return OK;
  if (A == eld::HexagonInfo::LINK_V71T || B == eld::HexagonInfo::LINK_V71T)
    return WA;
  return OK;
}

static const char *ISAs[eld::HexagonInfo::LAST_ISA] = {
    "v68", "v69", "v71", "v71t", "v73", "v75", "v77", "v79",
    "v81", "v83", "v85", "v87",  "v89", "v91", "v93"};

static const char *MCPUs[eld::HexagonInfo::LAST_ISA] = {
    "hexagonv68", "hexagonv69", "hexagonv71", "hexagonv71t", "hexagonv73",
    "hexagonv75", "hexagonv77", "hexagonv79", "hexagonv81",  "hexagonv83",
    "hexagonv85", "hexagonv87", "hexagonv89", "hexagonv91",  "hexagonv93",
};

static const uint32_t ISAsToEFlag[eld::HexagonInfo::LAST_ISA] = {
    llvm::ELF::EF_HEXAGON_MACH_V68, llvm::ELF::EF_HEXAGON_MACH_V69,
    llvm::ELF::EF_HEXAGON_MACH_V71, llvm::ELF::EF_HEXAGON_MACH_V71T,
    llvm::ELF::EF_HEXAGON_MACH_V73, llvm::ELF::EF_HEXAGON_MACH_V75,
    llvm::ELF::EF_HEXAGON_MACH_V77, llvm::ELF::EF_HEXAGON_MACH_V79,
    llvm::ELF::EF_HEXAGON_MACH_V81, llvm::ELF::EF_HEXAGON_MACH_V83,
    llvm::ELF::EF_HEXAGON_MACH_V85, llvm::ELF::EF_HEXAGON_MACH_V87,
    llvm::ELF::EF_HEXAGON_MACH_V89, llvm::ELF::EF_HEXAGON_MACH_V91,
    llvm::ELF::EF_HEXAGON_MACH_V93,
};

std::string HexagonInfo::flagString(uint64_t flag) const {
  return getArchStr(flag);
}

llvm::StringRef HexagonInfo::getOutputMCPU() const {
  return MCPUs[translateFlag(getELFFlags())];
}

//===----------------------------------------------------------------------===//
// HexagonInfo
//===----------------------------------------------------------------------===//
HexagonInfo::HexagonInfo(LinkerConfig &Config) : TargetInfo(Config) {}

bool HexagonInfo::initialize() {
  CmdLineFlag = LINK_UNKNOWN;
  if (targetOptions().getTargetCPU().empty())
    return true;

  // No support for deprecated architectures in the command line.
  CmdLineFlag = llvm::StringSwitch<uint64_t>(targetOptions().getTargetCPU())
                    .Case("hexagonv68", llvm::ELF::EF_HEXAGON_MACH_V68)
                    .Case("hexagonv69", llvm::ELF::EF_HEXAGON_MACH_V69)
                    .Case("hexagonv71", llvm::ELF::EF_HEXAGON_MACH_V71)
                    .Case("hexagonv71t", llvm::ELF::EF_HEXAGON_MACH_V71T)
                    .Case("hexagonv73", llvm::ELF::EF_HEXAGON_MACH_V73)
                    .Case("hexagonv75", llvm::ELF::EF_HEXAGON_MACH_V75)
                    .Case("hexagonv77", llvm::ELF::EF_HEXAGON_MACH_V77)
                    .Case("hexagonv79", llvm::ELF::EF_HEXAGON_MACH_V79)
                    .Case("hexagonv81", llvm::ELF::EF_HEXAGON_MACH_V81)
                    .Case("hexagonv83", llvm::ELF::EF_HEXAGON_MACH_V83)
                    .Case("hexagonv85", llvm::ELF::EF_HEXAGON_MACH_V85)
                    .Case("hexagonv87", llvm::ELF::EF_HEXAGON_MACH_V87)
                    .Case("hexagonv89", llvm::ELF::EF_HEXAGON_MACH_V89)
                    .Case("hexagonv91", llvm::ELF::EF_HEXAGON_MACH_V91)
                    .Case("hexagonv93", llvm::ELF::EF_HEXAGON_MACH_V93)
                    .Default(LINK_UNKNOWN);
  if (CmdLineFlag == -1) {
    getConfig().raise(Diag::fatal_unsupported_emulation)
        << targetOptions().getTargetCPU();
    return false;
  }

  return true;
}

uint64_t HexagonInfo::translateFlag(uint64_t Flag) const {
  // Only bits [11:0] are used for flags.
  Flag &= 0xFFFF;
  std::string pflagStr = getArchStr(Flag);
  switch (Flag) {
  /// FIXME: why do we check both, until v77 where we start only checking for
  /// the machine?
  case LINK_V68:
  case llvm::ELF::EF_HEXAGON_MACH_V68:
    return LINK_V68;
  case LINK_V69:
  case llvm::ELF::EF_HEXAGON_MACH_V69:
    return LINK_V69;
  case LINK_V71:
  case llvm::ELF::EF_HEXAGON_MACH_V71:
    return LINK_V71;
  case LINK_V71T:
  case llvm::ELF::EF_HEXAGON_MACH_V71T:
    return LINK_V71T;
  case LINK_V73:
  case llvm::ELF::EF_HEXAGON_MACH_V73:
    return LINK_V73;
  case LINK_V75:
  case llvm::ELF::EF_HEXAGON_MACH_V75:
    return LINK_V75;
  case llvm::ELF::EF_HEXAGON_MACH_V77:
    return LINK_V77;
  case llvm::ELF::EF_HEXAGON_MACH_V79:
    return LINK_V79;
  case llvm::ELF::EF_HEXAGON_MACH_V81:
    return LINK_V81;
  case llvm::ELF::EF_HEXAGON_MACH_V83:
    return LINK_V83;
  case llvm::ELF::EF_HEXAGON_MACH_V85:
    return LINK_V85;
  case llvm::ELF::EF_HEXAGON_MACH_V87:
    return LINK_V87;
  case llvm::ELF::EF_HEXAGON_MACH_V89:
    return LINK_V89;
  case llvm::ELF::EF_HEXAGON_MACH_V91:
    return LINK_V91;
  case llvm::ELF::EF_HEXAGON_MACH_V93:
    return LINK_V93;
  default:
    llvm_unreachable(llvm::Twine("Unknown flag " + pflagStr).str().c_str());
  }
}

std::string HexagonInfo::getArchStr(uint64_t Flag) const {
  Flag &= 0XFFFF;
  switch (Flag) {
  case llvm::ELF::EF_HEXAGON_MACH_V2:
    return "hexagonv2";
  case llvm::ELF::EF_HEXAGON_MACH_V3:
    return "hexagonv3";
  case llvm::ELF::EF_HEXAGON_MACH_V4:
    return "hexagonv4";
  case llvm::ELF::EF_HEXAGON_MACH_V5:
    return "hexagonv5";
  case llvm::ELF::EF_HEXAGON_MACH_V55:
    return "hexagonv55";
  case llvm::ELF::EF_HEXAGON_MACH_V60:
    return "hexagonv60";
  case llvm::ELF::EF_HEXAGON_MACH_V61:
    return "hexagonv61";
  case llvm::ELF::EF_HEXAGON_MACH_V62:
    return "hexagonv62";
  case llvm::ELF::EF_HEXAGON_MACH_V65:
    return "hexagonv65";
  case llvm::ELF::EF_HEXAGON_MACH_V66:
    return "hexagonv66";
  case llvm::ELF::EF_HEXAGON_MACH_V67:
    return "hexagonv67";
  case llvm::ELF::EF_HEXAGON_MACH_V67T:
    return "hexagonv67t";
  case llvm::ELF::EF_HEXAGON_MACH_V68:
    return "hexagonv68";
  case llvm::ELF::EF_HEXAGON_MACH_V69:
    return "hexagonv69";
  case llvm::ELF::EF_HEXAGON_MACH_V71:
    return "hexagonv71";
  case llvm::ELF::EF_HEXAGON_MACH_V71T:
    return "hexagonv71t";
  case llvm::ELF::EF_HEXAGON_MACH_V73:
    return "hexagonv73";
  case llvm::ELF::EF_HEXAGON_MACH_V75:
    return "hexagonv75";
  case llvm::ELF::EF_HEXAGON_MACH_V77:
    return "hexagonv77";
  case llvm::ELF::EF_HEXAGON_MACH_V79:
    return "hexagonv79";
  case llvm::ELF::EF_HEXAGON_MACH_V81:
    return "hexagonv81";
  case llvm::ELF::EF_HEXAGON_MACH_V83:
    return "hexagonv83";
  case llvm::ELF::EF_HEXAGON_MACH_V85:
    return "hexagonv85";
  case llvm::ELF::EF_HEXAGON_MACH_V87:
    return "hexagonv87";
  case llvm::ELF::EF_HEXAGON_MACH_V89:
    return "hexagonv89";
  case llvm::ELF::EF_HEXAGON_MACH_V91:
    return "hexagonv91";
  case llvm::ELF::EF_HEXAGON_MACH_V93:
    return "hexagonv93";
  default:
    break;
  }
  return "";
}

// Is this a deprecated architecture and the linker removed support for it.
HexagonInfo::ArchSupport HexagonInfo::getArchSupport(uint64_t Flag) const {
  Flag &= 0XFFFF;
  switch (Flag) {
  case llvm::ELF::EF_HEXAGON_MACH_V2:
  case llvm::ELF::EF_HEXAGON_MACH_V3:
  case llvm::ELF::EF_HEXAGON_MACH_V4:
  case llvm::ELF::EF_HEXAGON_MACH_V5:
  case llvm::ELF::EF_HEXAGON_MACH_V55:
    return HexagonInfo::ArchSupport::DeprecatedAndNoSupportExists;
  case llvm::ELF::EF_HEXAGON_MACH_V60:
  case llvm::ELF::EF_HEXAGON_MACH_V61:
  case llvm::ELF::EF_HEXAGON_MACH_V62:
  case llvm::ELF::EF_HEXAGON_MACH_V65:
  case llvm::ELF::EF_HEXAGON_MACH_V66:
  case llvm::ELF::EF_HEXAGON_MACH_V67:
  case llvm::ELF::EF_HEXAGON_MACH_V67T:
    return HexagonInfo::ArchSupport::Deprecated;
  case llvm::ELF::EF_HEXAGON_MACH_V68:
  case llvm::ELF::EF_HEXAGON_MACH_V69:
    return HexagonInfo::ArchSupport::Supported;
  case llvm::ELF::EF_HEXAGON_MACH_V71:
  case llvm::ELF::EF_HEXAGON_MACH_V71T:
  case llvm::ELF::EF_HEXAGON_MACH_V73:
  case llvm::ELF::EF_HEXAGON_MACH_V75:
  case llvm::ELF::EF_HEXAGON_MACH_V77:
  case llvm::ELF::EF_HEXAGON_MACH_V79:
  case llvm::ELF::EF_HEXAGON_MACH_V81:
  case llvm::ELF::EF_HEXAGON_MACH_V83:
  case llvm::ELF::EF_HEXAGON_MACH_V85:
  case llvm::ELF::EF_HEXAGON_MACH_V87:
  case llvm::ELF::EF_HEXAGON_MACH_V89:
  case llvm::ELF::EF_HEXAGON_MACH_V91:
  case llvm::ELF::EF_HEXAGON_MACH_V93:
    return HexagonInfo::ArchSupport::Supported;
  default:
    break;
  }
  return HexagonInfo::ArchSupport::NotSupported;
}

bool HexagonInfo::checkFlags(uint64_t Flag, const InputFile *Input, bool) {
  if (!Flag) {
    if (Input->isBinaryFile())
      ZeroFlagsOK = true;
    return true;
  }

  if (CmdLineFlag != LINK_UNKNOWN)
    OutputELFFlag = CmdLineFlag;

  HexagonInfo::ArchSupport archSupport = getArchSupport(Flag);

  if (archSupport == ArchSupport::NotSupported) {
    getConfig().raise(Diag::not_supported_isa)
        << getArchStr(Flag) << Input->getInput()->decoratedPath();
    return false;
  }

  if (archSupport == ArchSupport::DeprecatedAndNoSupportExists) {
    getConfig().raise(Diag::deprecated_and_no_support_exists)
        << getArchStr(Flag) << Input->getInput()->decoratedPath();
    return false;
  }

  if (archSupport == ArchSupport::Deprecated) {
    getConfig().raise(Diag::deprecated_isa)
        << getArchStr(Flag) << Input->getInput()->decoratedPath();
    // Reset Flag to the architecture that is supported by the toolchain.
    Flag = getLowestSupportedArch();
  }

  if (OutputELFFlag == LINK_UNKNOWN) {
    if (OutputELFFlag < (int64_t)Flag)
      OutputELFFlag = Flag;
  }

  CompatibilityAction action =
      getCompatibilityAction(translateFlag(OutputELFFlag), translateFlag(Flag));
  switch (action) {
  case NS:
  case ER:
    getConfig().raise(Diag::fatal_unsupported_ISA)
        << Input->getInput()->decoratedPath() << ISAs[translateFlag(Flag)];
    return false;
  case WA:
    getConfig().raise(Diag::incompatible_input_architecture)
        << Input->getInput()->decoratedPath() << getArchStr(Flag)
        << getArchStr(OutputELFFlag);
    LLVM_FALLTHROUGH;
  case OK:
    if (OutputELFFlag < (int64_t)Flag)
      OutputELFFlag = Flag;
    break;
  }

  return true;
}

/// flags - the value of ElfXX_Ehdr::e_flags
uint64_t HexagonInfo::getELFFlags() const {
  if (OutputELFFlag == LINK_UNKNOWN && ZeroFlagsOK)
    return 0;
  int32_t OutputFlag = OutputELFFlag;
  if (CmdLineFlag != LINK_UNKNOWN) {
    if (OutputFlag == LINK_UNKNOWN)
      OutputFlag = CmdLineFlag;
    CompatibilityAction action = getCompatibilityAction(
        translateFlag(CmdLineFlag), translateFlag(OutputFlag));
    switch (action) {
    case NS:
    case ER:
      getConfig().raise(Diag::fatal_unsupported_ISA)
          << targetOptions().getTargetCPU() << ISAs[translateFlag(OutputFlag)];
      LLVM_FALLTHROUGH;
    case WA:
      getConfig().raise(Diag::incompatible_architecture)
          << targetOptions().getTargetCPU();
      LLVM_FALLTHROUGH;
    case OK:
      if (OutputFlag < CmdLineFlag)
        OutputFlag = CmdLineFlag;
      break;
    }
  }
  if (OutputFlag != LINK_UNKNOWN)
    return ISAsToEFlag[translateFlag(OutputFlag)];
  return getLowestSupportedArch();
}

uint64_t HexagonInfo::getLowestSupportedArch() const {
  // Default target CPU == V68.
  return llvm::ELF::EF_HEXAGON_MACH_V68;
}

uint8_t HexagonInfo::OSABI() const { return llvm::ELF::ELFOSABI_NONE; }

uint64_t
HexagonInfo::getABIPageSize(bool linkerScriptHasSectionsCommand) const {
  if (targetOptions().getTriple().isOSLinux())
    return 0x10000;
  return TargetInfo::getABIPageSize(linkerScriptHasSectionsCommand);
}

bool HexagonInfo::InitializeDefaultMappings(Module &LinkModule) {
  LinkerScript &Script = LinkModule.getScript();
  if (Script.getLinkerScriptHasSectionsCommand())
    return true;
  if (getConfig().isLinkPartial())
    return true;
  Script.getSectionMap().insert(".sdata.1", ".sdata");
  Script.getSectionMap().insert(".sdata.2", ".sdata");
  Script.getSectionMap().insert(".sdata.4", ".sdata");
  Script.getSectionMap().insert(".sdata.8", ".sdata");
  Script.getSectionMap().insert(".sdata*", ".sdata");
  Script.getSectionMap().insert(".sdata", ".sdata");
  Script.getSectionMap().insert(".sbss.1", ".sdata");
  Script.getSectionMap().insert(".sbss.2", ".sdata");
  Script.getSectionMap().insert(".sbss.4", ".sdata");
  Script.getSectionMap().insert(".sbss.8", ".sdata");
  Script.getSectionMap().insert(".sbss*", ".sdata");
  Script.getSectionMap().insert(".sbss", ".sdata");
  Script.getSectionMap().insert(".scommon.1", ".sdata");
  Script.getSectionMap().insert(".scommon.1.*", ".sdata");
  Script.getSectionMap().insert(".scommon.2", ".sdata");
  Script.getSectionMap().insert(".scommon.2.*", ".sdata");
  Script.getSectionMap().insert(".scommon.4", ".sdata");
  Script.getSectionMap().insert(".scommon.4.*", ".sdata");
  Script.getSectionMap().insert(".scommon.8", ".sdata");
  Script.getSectionMap().insert(".scommon.8.*", ".sdata");
  Script.getSectionMap().insert(".scommon*", ".sdata");
  Script.getSectionMap().insert(".lita", ".sdata");
  Script.getSectionMap().insert(".lit4", ".sdata");
  Script.getSectionMap().insert(".lit8", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.s.*", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.sb.*", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.sb.*", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.la*", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.l4*", ".sdata");
  Script.getSectionMap().insert(".gnu.linkonce.l8*", ".sdata");
  Script.getSectionMap().insert(".hexagon.attributes*", ".hexagon.attributes");
  // These entries will take precedence over platform-independent ones defined
  // later in TargetInfo::InitializeDefaultMappings.
  if (getConfig().getOptions().hasNow()) {
    Script.getSectionMap().insert(".got", ".got");
    Script.getSectionMap().insert(".got.plt", ".got");
  }
  Script.getSectionMap().insert(".gnu.linkonce.l8*", ".sdata");
  return TargetInfo::InitializeDefaultMappings(LinkModule);
}
