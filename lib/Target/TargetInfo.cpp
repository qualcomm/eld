//===- TargetInfo.cpp------------------------------------------------------===//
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
#include "eld/Target/TargetInfo.h"
#include "eld/Core/Module.h"
#include "eld/Script/WildcardPattern.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/ErrorHandling.h"
#include <string>
#include <vector>

using namespace eld;

namespace {

struct NameMap {
  const char *From; ///< the prefix of the input string. (match FROM*)
  const char *To;   ///< the output string.
  InputSectDesc::Policy Policy; /// mark whether the input is kept in GC
  WildcardPattern::SortPolicy SortPolicy = WildcardPattern::SORT_NONE;
};

const NameMap map[] = {
    {".text.unlikely", ".text", InputSectDesc::NoKeep},
    {".text.unlikely.*", ".text", InputSectDesc::NoKeep},
    {".text.cold", ".text", InputSectDesc::NoKeep},
    {".text.cold.*", ".text", InputSectDesc::NoKeep},
    {".text.exit", ".text", InputSectDesc::NoKeep},
    {".text.exit.*", ".text", InputSectDesc::NoKeep},
    {".text.hot", ".text", InputSectDesc::NoKeep},
    {".text.hot.*", ".text", InputSectDesc::NoKeep},
    {".text*", ".text", InputSectDesc::NoKeep},
    {".rodata*", ".rodata", InputSectDesc::NoKeep},
    {".data.rel.ro.local*", ".data.rel.ro.local", InputSectDesc::NoKeep},
    {".data.rel.ro*", ".data.rel.ro", InputSectDesc::NoKeep},
    {".data.hot", ".data", InputSectDesc::NoKeep},
    {".data.hot.*", ".data", InputSectDesc::NoKeep},
    {".data.cold", ".data", InputSectDesc::NoKeep},
    {".data.cold.*", ".data", InputSectDesc::NoKeep},
    {".data*", ".data", InputSectDesc::NoKeep},
    {".bss*", ".bss", InputSectDesc::NoKeep},
    {".tdata*", ".tdata", InputSectDesc::NoKeep},
    {".tbss*", ".tbss", InputSectDesc::NoKeep},
    {".init", ".init", InputSectDesc::Keep},
    {".fini", ".fini", InputSectDesc::Keep},
    {".preinit_array*", ".preinit_array", InputSectDesc::Keep,
     WildcardPattern::SORT_BY_INIT_PRIORITY},
    {".init_array*", ".init_array", InputSectDesc::Keep,
     WildcardPattern::SORT_BY_INIT_PRIORITY},
    {".fini_array*", ".fini_array", InputSectDesc::Keep,
     WildcardPattern::SORT_BY_INIT_PRIORITY},
    // TODO: Support DT_INIT_ARRAY for all constructors?
    {".ctors*", ".ctors", InputSectDesc::Keep},
    {".dtors*", ".dtors", InputSectDesc::Keep},
    {".eh_frame", ".eh_frame", InputSectDesc::Keep},
    {".eh_frame_hdr", ".eh_frame_hdr", InputSectDesc::Keep},
    {".sframe", ".sframe", InputSectDesc::Keep},
    {".jcr", ".jcr", InputSectDesc::Keep},
    // FIXME: in GNU ld, if we are creating a shared object .sdata2 and .sbss2
    // sections would be handled differently.
    {".lrodata*", ".lrodata", InputSectDesc::NoKeep},
    {".ldata*", ".ldata", InputSectDesc::NoKeep},
    {".lbss*", ".lbss", InputSectDesc::NoKeep},
    {".gcc_except_table*", ".gcc_except_table", InputSectDesc::Keep},
    {".gnu.build.attributes*", ".gnu.build.attributes", InputSectDesc::NoKeep},
    {".gnu.linkonce.d.rel.ro.local*", ".data.rel.ro.local",
     InputSectDesc::NoKeep},
    {".gnu.linkonce.d.rel.ro*", ".data.rel.ro", InputSectDesc::NoKeep},
    {".gnu.linkonce.r*", ".rodata", InputSectDesc::NoKeep},
    {".gnu.linkonce.d*", ".data", InputSectDesc::NoKeep},
    {".gnu.linkonce.b*", ".bss", InputSectDesc::NoKeep},
    {".gnu.linkonce.wi*", ".debug_info", InputSectDesc::NoKeep},
    {".debug_info*", ".debug_info", InputSectDesc::NoKeep},
    {".gnu.linkonce.td*", ".tdata", InputSectDesc::NoKeep},
    {".gnu.linkonce.tb*", ".tbss", InputSectDesc::NoKeep},
    {".gnu.linkonce.t*", ".text", InputSectDesc::NoKeep},
    {".gnu.linkonce.lr*", ".lrodata", InputSectDesc::NoKeep},
    {".gnu.linkonce.lb*", ".lbss", InputSectDesc::NoKeep},
    {".gnu.linkonce.l*", ".ldata", InputSectDesc::NoKeep},
    {"COMMON.*", ".bss", InputSectDesc::NoKeep},
};
} // namespace
//===----------------------------------------------------------------------===//
// TargetInfo
//===----------------------------------------------------------------------===//
TargetInfo::TargetInfo(LinkerConfig &Config) : LinkConfig(Config) {}

bool TargetInfo::checkFlags(uint64_t, const InputFile *, bool) { return true; }

std::string TargetInfo::flagString(uint64_t) const { return ""; }

uint8_t TargetInfo::OSABI() const {
  if (OSAbi)
    return *OSAbi;
  return llvm::ELF::ELFOSABI_NONE;
}

bool TargetInfo::InitializeDefaultMappings(Module &LinkModule) {
  LinkerScript &Script = LinkModule.getScript();
  // set up section map
  if (!Script.getLinkerScriptHasSectionsCommand() &&
      !getConfig().isLinkPartial()) {
    for (auto &elem : map) {
      std::pair<SectionMap::mapping, bool> res = Script.getSectionMap().insert(
          elem.From, elem.To, elem.Policy, elem.SortPolicy);
      if (!res.second)
        return false;
    }
    getConfig().getTargetOptions().addEntrySection(Script,
                                                   ".text*personality*");
    getConfig().getTargetOptions().addEntrySection(Script,
                                                   ".data*personality*");
  }

  if (!getConfig().isLinkPartial()) {
    Script.getSectionMap().insert(".got", ".got");
    Script.getSectionMap().insert(".got.plt", ".got.plt");
  }

  return true;
}

llvm::StringRef TargetInfo::getOutputMCPU() const {
  return getConfig().getTargetOptions().getTargetCPU();
}

uint8_t TargetInfo::ELFClass() const {
  if (getConfig().getTargetOptions().is32Bits())
    return llvm::ELF::ELFCLASS32;
  if (getConfig().getTargetOptions().is64Bits())
    return llvm::ELF::ELFCLASS64;
  llvm_unreachable("Invalid target architecture!");
}

TargetInfo::TargetRelocationType TargetInfo::getTargetRelocationType() const {
  return RelocType;
}

void TargetInfo::setOSABI(const InputFile &In, const uint8_t ABI) {
  if (!OSAbi) {
    OSAbi = ABI;
    return;
  }
  if ((OSAbi != ABI) && getConfig().showOSABIWarnings()) {
    getConfig().raise(Diag::warning_abi_differences)
        << In.getInput()->decoratedPath()
        << std::string(llvm::ELF::convertOSABIToName(ABI))
        << std::string(llvm::ELF::convertOSABIToName(*OSAbi));
  }
  auto IsOSABINone = [](uint8_t T) { return T == llvm::ELF::ELFOSABI_NONE; };
  if (IsOSABINone(*OSAbi) && !IsOSABINone(ABI))
    OSAbi = ABI;
}
