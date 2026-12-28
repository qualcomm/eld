//===- ARMAttributeFragment.cpp--------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ARMAttributeFragment.h"
#include "ARMLDBackend.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ObjectFile.h"
#include "llvm/Support/ARMAttributeParser.h"

using namespace eld;

//===----------------------------------------------------------------------===//
// ARMAttributeFragment
//===----------------------------------------------------------------------===//

namespace {
#define R9StrCase(S)                                                           \
  case llvm::ARMBuildAttrs::R9Is##S:                                           \
    return #S;
static std::string R9Str(uint32_t R9) {
  switch (R9) {
    R9StrCase(GPR);
    R9StrCase(SB);
    R9StrCase(TLSPointer);
  case llvm::ARMBuildAttrs::R9Reserved:
    return "Reserved";
  default:
    break;
  }
  return std::to_string(R9);
}
#undef R9StrCase
#define PCS_RWCase(S)                                                          \
  case llvm::ARMBuildAttrs::AddressRW##S:                                      \
    return #S;
static std::string PCS_RWStr(uint32_t Base) {
  switch (Base) {
    PCS_RWCase(PCRel);
    PCS_RWCase(SBRel);
    PCS_RWCase(None);
  default:
    break;
  }
  return std::to_string(Base);
}
#undef PCS_RWCase
#define PCS_ROCase(S)                                                          \
  case llvm::ARMBuildAttrs::AddressRO##S:                                      \
    return #S;
static std::string PCS_ROStr(uint32_t Base) {
  switch (Base) {
    PCS_ROCase(PCRel);
    PCS_ROCase(None);
  default:
    break;
  }
  return std::to_string(Base);
}
#undef PCS_ROCase

#define CPUArchProfileCase(S)                                                  \
  case llvm::ARMBuildAttrs::S##Profile:                                        \
    return #S;
static std::string CPUArchProfileStr(uint32_t CPUProfile) {
  switch (CPUProfile) {
    CPUArchProfileCase(Application);
    CPUArchProfileCase(RealTime);
    CPUArchProfileCase(MicroController);
    CPUArchProfileCase(System);
  default:
    break;
  }
  return "";
}
#undef CPUArchProfileCase
} // namespace

ARMAttributeFragment::ARMAttributeFragment(ELFSection *O)
    : TargetFragment(TargetFragment::Kind::Attributes, O, nullptr,
                     O->getAddrAlign(), 0) {}

ARMAttributeFragment::~ARMAttributeFragment() = default;

const std::string ARMAttributeFragment::getName() const {
  return "Fragment for ARM Attributes";
}

size_t ARMAttributeFragment::getSize() const {
  return ARMAttributeContents.size();
}

eld::Expected<void> ARMAttributeFragment::emit(MemoryRegion &Mr, Module &M,
                                               const LinkerConfig &Config) {
  if (!getSize())
    return {};
  uint8_t *out = Mr.begin() + getOffset(Config.getDiagEngine());
  memcpy(out, ARMAttributeContents.begin(), getSize());
  return {};
}

void ARMAttributeFragment::dump(llvm::raw_ostream &OS) {}

void ARMAttributeFragment::updateSupportedARMFeatures(
    const llvm::ARMAttributeParser &Parser, eld::Module &M, ObjectFile *Obj,
    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> attr =
      Parser.getAttributeValue(llvm::ARMBuildAttrs::CPU_arch);
  if (!attr.has_value())
    return;
  auto arch = attr.value();
  switch (arch) {
  case llvm::ARMBuildAttrs::Pre_v4:
  case llvm::ARMBuildAttrs::v4:
  case llvm::ARMBuildAttrs::v4T:
    // Architectures prior to v5 do not support BLX instruction
    break;
  case llvm::ARMBuildAttrs::v5T:
  case llvm::ARMBuildAttrs::v5TE:
  case llvm::ARMBuildAttrs::v5TEJ:
  case llvm::ARMBuildAttrs::v6:
  case llvm::ARMBuildAttrs::v6KZ:
  case llvm::ARMBuildAttrs::v6K: {
    if (M.getPrinter()->isVerbose())
      DiagEngine->raise(Diag::record_arm_attribute)
          << "BLX" << Obj->getInput()->decoratedPath();
    OutputAttributes.ArmHasBlx = true;
    Obj->recordFeature("blx");
    // Architectures used in pre-Cortex processors do not support
    // The J1 = 1 J2 = 1 Thumb branch range extension, with the exception
    // of Architecture v6T2 (arm1156t2-s and arm1156t2f-s) that do.
    break;
  }
  default:
    // All other Architectures have BLX and extended branch encoding
    OutputAttributes.ArmHasBlx = true;
    Obj->recordFeature("blx");
    if (M.getPrinter()->isVerbose())
      DiagEngine->raise(Diag::record_arm_attribute)
          << "BLX" << Obj->getInput()->decoratedPath();
    OutputAttributes.ArmJ1J2BranchEncoding = true;
    Obj->recordFeature("j1j2");
    if (M.getPrinter()->isVerbose())
      DiagEngine->raise(Diag::record_arm_attribute)
          << "J1J2" << Obj->getInput()->decoratedPath();
    if (arch != llvm::ARMBuildAttrs::v6_M &&
        arch != llvm::ARMBuildAttrs::v6S_M) {
      // All Architectures used in Cortex processors with the exception
      // of v6-M and v6S-M have the MOVT and MOVW instructions.
      OutputAttributes.ArmHasMovtMovw = true;
      Obj->recordFeature("movtmovw");
      if (M.getPrinter()->isVerbose())
        DiagEngine->raise(Diag::record_arm_attribute)
            << "MovtMovw" << Obj->getInput()->decoratedPath();
      break;
    }
  }
}

// For ARM only, to set the EF_ARM_ABI_FLOAT_SOFT or EF_ARM_ABI_FLOAT_HARD
// flag in the ELF Header we need to look at Tag_ABI_VFP_args to find out how
// the input objects have been compiled.
bool ARMAttributeFragment::updateARMVFPArgs(
    const llvm::ARMAttributeParser &Attributes, eld::Module &M, ObjectFile *F,
    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> attr =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::ABI_VFP_args);
  if (!attr.has_value())
    // If an ABI tag isn't present then it is implicitly given the value of 0
    // which maps to ARMBuildAttrs::BaseAAPCS. However many assembler files,
    // including some in glibc that don't use FP args (and should have value 3)
    // don't have the attribute so we do not consider an implicit value of 0
    // as a clash.
    return true;

  bool WarnMismatch = Config.getOptions().getWarnMismatch();
  unsigned VfpArgs = attr.value();
  ARMVFPArgKind arg = ARMVFPArgKind::Default;
  switch (VfpArgs) {
  case llvm::ARMBuildAttrs::BaseAAPCS:
    arg = ARMVFPArgKind::Base;
    break;
  case llvm::ARMBuildAttrs::HardFPAAPCS:
    arg = ARMVFPArgKind::VFP;
    break;
  case llvm::ARMBuildAttrs::ToolChainFPPCS:
    // Tool chain specific convention that conforms to neither AAPCS variant.
    arg = ARMVFPArgKind::ToolChain;
    break;
  case llvm::ARMBuildAttrs::CompatibleFPAAPCS:
    // Object compatible with all conventions.
    return true;
  default: {
    std::string ErrorMsg =
        "unknown Tag_ABI_VFP_args value: " + std::to_string(VfpArgs);
    DiagEngine->raise(Diag::attribute_parsing_error)
        << F->getInput()->decoratedPath() << ErrorMsg;
    if (WarnMismatch)
      return false;
    break;
  }
  }
  // Follow ld.bfd and error if there is a mix of calling conventions.
  if (OutputAttributes.ArmVFPArgs != arg &&
      OutputAttributes.ArmVFPArgs != ARMVFPArgKind::Default) {
    DiagEngine->raise(Diag::attribute_parsing_error)
        << F->getInput()->decoratedPath() << "incompatible Tag_ABI_VFP_args";
    if (WarnMismatch)
      return false;
  }
  std::string VFPStr = "ARM VFP " + std::to_string((uint32_t)arg);
  F->recordFeature(VFPStr);
  if (M.getPrinter()->isVerbose()) {
    DiagEngine->raise(Diag::record_arm_attribute)
        << VFPStr << F->getInput()->decoratedPath();
  }
  // The first input with Tag_ABI_VFP_args establishes the convention, as the
  // first object establishes the EABI version in ARMInfo::checkFlags(). With
  // --no-warn-mismatch a conflicting input is only diagnosed and does not
  // override it, matching ld.bfd and lld.
  if (OutputAttributes.ArmVFPArgs == ARMVFPArgKind::Default)
    OutputAttributes.ArmVFPArgs = arg;
  return true;
}

bool ARMAttributeFragment::updatePCS(const llvm::ARMAttributeParser &Attributes,
                                     eld::Module &M, ObjectFile *F,
                                     const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> R9Attribute =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::ABI_PCS_R9_use);
  if (!R9Attribute.has_value())
    return true;
  unsigned R9Args = R9Attribute.value();
  std::string R9Usage = R9Str(R9Args);
  F->recordFeature(R9Usage);
  if (M.getPrinter()->isVerbose()) {
    DiagEngine->raise(Diag::record_arm_attribute)
        << R9Usage << F->getInput()->decoratedPath();
  }
  if (!OutputAttributes.ArmR9Args) {
    OutputAttributes.ArmR9Args = R9Args;
    return true;
  }
  if (OutputAttributes.ArmR9Args != R9Args) {
    DiagEngine->raise(Diag::err_mismatch_r9_use)
        << R9Str(*OutputAttributes.ArmR9Args) << R9Str(R9Args)
        << F->getInput()->decoratedPath();
    if (Config.getOptions().getWarnMismatch())
      return false;
  }
  return true;
}

bool ARMAttributeFragment::updatePCSRO(
    const llvm::ARMAttributeParser &Attributes, eld::Module &M, ObjectFile *F,
    const LinkerConfig &Config) {
  std::optional<unsigned> attr =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::ABI_PCS_RO_data);
  if (!attr.has_value())
    return true;
  unsigned ABIPCSRODataVal = attr.value();
  std::string PCSRODataStr = PCS_ROStr(ABIPCSRODataVal);
  F->recordFeature(PCSRODataStr);
  if (M.getPrinter()->isVerbose()) {
    Config.raise(Diag::record_arm_attribute)
        << PCSRODataStr << F->getInput()->decoratedPath();
  }
  if (!OutputAttributes.ABIPCSROData) {
    OutputAttributes.ABIPCSROData = ABIPCSRODataVal;
    return true;
  }
  if (OutputAttributes.ABIPCSROData != ABIPCSRODataVal) {
    Config.raise(Diag::err_mismatch_r9_use)
        << PCS_ROStr(*OutputAttributes.ABIPCSROData)
        << PCS_ROStr(ABIPCSRODataVal) << F->getInput()->decoratedPath();
    if (Config.getOptions().getWarnMismatch())
      return false;
  }
  return true;
}

bool ARMAttributeFragment::updatePCSRW(
    const llvm::ARMAttributeParser &Attributes, eld::Module &M, ObjectFile *F,
    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> attr =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::ABI_PCS_RW_data);
  if (!attr.has_value())
    return true;
  unsigned ABIPCSRWDataVal = attr.value();
  std::string PCSRWDataStr = PCS_RWStr(ABIPCSRWDataVal);
  F->recordFeature(PCSRWDataStr);
  if (M.getPrinter()->isVerbose()) {
    DiagEngine->raise(Diag::record_arm_attribute)
        << PCSRWDataStr << F->getInput()->decoratedPath();
  }
  if (!OutputAttributes.ABIPCSRWData) {
    OutputAttributes.ABIPCSRWData = ABIPCSRWDataVal;
    return true;
  }
  if (OutputAttributes.ABIPCSRWData != ABIPCSRWDataVal) {
    DiagEngine->raise(Diag::err_mismatch_r9_use)
        << PCS_RWStr(*OutputAttributes.ABIPCSRWData)
        << PCS_RWStr(ABIPCSRWDataVal) << F->getInput()->decoratedPath();
    if (Config.getOptions().getWarnMismatch())
      return false;
  }
  return true;
}

bool ARMAttributeFragment::updateEnumSize(
    const llvm::ARMAttributeParser &Attributes, eld::Module &M, ObjectFile *F,
    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> attr =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::ABI_enum_size);
  if (!attr.has_value())
    return true;
  unsigned EnumSize = attr.value();
  std::string EnumSizeStr = "EnumSize " + std::to_string(EnumSize);
  F->recordFeature(EnumSizeStr);
  if (M.getPrinter()->isVerbose()) {
    DiagEngine->raise(Diag::record_arm_attribute)
        << EnumSizeStr << F->getInput()->decoratedPath();
  }
  if (!OutputAttributes.ArmEnumSize) {
    OutputAttributes.ArmEnumSize = EnumSize;
    return true;
  }
  if (OutputAttributes.ArmEnumSize != EnumSize) {
    DiagEngine->raise(Diag::warn_mismatch_enum_size)
        << F->getInput()->decoratedPath() << EnumSize
        << *OutputAttributes.ArmEnumSize;
    if (Config.getOptions().getWarnMismatch())
      return false;
  }
  return true;
}

bool ARMAttributeFragment::updateCPUArchProfile(
    const llvm::ARMAttributeParser &Attributes, eld::Module &M, ObjectFile *F,
    const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  std::optional<unsigned> attr =
      Attributes.getAttributeValue(llvm::ARMBuildAttrs::CPU_arch_profile);
  if (!attr.has_value())
    return true;
  unsigned CpuArchProfile = attr.value();
  F->recordFeature(CPUArchProfileStr(CpuArchProfile));
  if (M.getPrinter()->isVerbose()) {
    std::string CpuArchProfileStr =
        "CPUArchProfile " + CPUArchProfileStr(CpuArchProfile);
    DiagEngine->raise(Diag::record_arm_attribute)
        << CpuArchProfileStr << F->getInput()->decoratedPath();
  }
  if (!OutputAttributes.CpuArchProfile) {
    OutputAttributes.CpuArchProfile = CpuArchProfile;
    return true;
  }
  if (OutputAttributes.CpuArchProfile != CpuArchProfile) {
    DiagEngine->raise(Diag::err_mismatch_attr)
        << "CPU Arch Profile" << F->getInput()->decoratedPath()
        << CPUArchProfileStr(CpuArchProfile)
        << CPUArchProfileStr(*OutputAttributes.CpuArchProfile);
    return false;
  }
  return true;
}

bool ARMAttributeFragment::updateAttributes(llvm::StringRef Contents,
                                            eld::Module &M, ObjectFile *Obj,
                                            const LinkerConfig &Config) {
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  llvm::ARMAttributeParser Parser;
  bool retval = true;
  llvm::ArrayRef<uint8_t> Data =
      llvm::ArrayRef((const uint8_t *)Contents.data(), Contents.size());
  if (llvm::Error E = Parser.parse(Data, llvm::endianness::little)) {
    DiagEngine->raise(Diag::attribute_parsing_error)
        << Obj->getInput()->decoratedPath() << llvm::toString(std::move(E));
    // Ignore error
    (void)(std::move(E));
    retval = false;
    return retval;
  }
  updateSupportedARMFeatures(Parser, M, Obj, Config);
  if (!updateARMVFPArgs(Parser, M, Obj, Config))
    retval = false;
  if (!updatePCS(Parser, M, Obj, Config))
    retval = false;
  if (!updatePCSRO(Parser, M, Obj, Config))
    retval = false;
  if (!updatePCSRW(Parser, M, Obj, Config))
    retval = false;
  if (!updateEnumSize(Parser, M, Obj, Config))
    retval = false;
  if (!updateCPUArchProfile(Parser, M, Obj, Config))
    retval = false;
  if (!ARMAttributeContents.size())
    ARMAttributeContents = Contents;
  return retval;
}

bool ARMAttributeFragment::isCPUProfileMicroController() const {
  if (!OutputAttributes.CpuArchProfile)
    return false;
  return (*OutputAttributes.CpuArchProfile ==
          llvm::ARMBuildAttrs::MicroControllerProfile);
}

bool ARMAttributeFragment::hasJ1J2Encoding() const {
  return OutputAttributes.ArmJ1J2BranchEncoding;
}

bool ARMAttributeFragment::hasMovtMovW() const {
  return OutputAttributes.ArmHasMovtMovw;
}
