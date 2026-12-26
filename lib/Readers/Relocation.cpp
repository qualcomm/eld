//===- Relocation.cpp------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "eld/Readers/Relocation.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/Input.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Script/Assignment.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/Relocator.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/DataTypes.h"
#include "llvm/Support/ManagedStatic.h"

namespace eld {
class DiagnosticEngine;
}

using namespace eld;

static llvm::DenseMap<const Relocation *, FragmentRef *>
    ReplacementFragmentRefs;

//===----------------------------------------------------------------------===//
// Relocation Factory Methods
//===----------------------------------------------------------------------===//

/// Create - produce an empty relocation entry
Relocation *Relocation::Create() { return make<Relocation>(0, nullptr, 0, 0); }

/// Create - produce a relocation entry
/// @param Kind    [in] the type of the relocation entry
/// @param Location [in] the place to apply the relocation
/// @param Value  [in] the addend of the relocation entry
Relocation *Relocation::Create(Type Kind, Size SizeInBits,
                               FragmentRef *Location, Address Value) {
  DWord Data = 0;
  Size SizeInBytes = SizeInBits / 8;
  ASSERT(SizeInBytes <= sizeof(Data), "unexpected relocation size.");
  if (SizeInBytes != 0)
    Location->memcpy(&Data, SizeInBytes);
  return make<Relocation>(Kind, Location, Value, Data);
}

//===----------------------------------------------------------------------===//
// Relocation
//===----------------------------------------------------------------------===//
Relocation::Relocation(Relocation::Type Kind, FragmentRef *Location,
                       Relocation::Address Value, Relocation::DWord Data)
    : TargetRef(Location), Addend(Value), TargetData(Data), RelocType(Kind) {}

Relocation::Relocation(const Relocator *TargetRelocator, Relocation::Type Kind,
                       FragmentRef *Location, Relocation::Address Value)
    : TargetRef(Location), Addend(Value), RelocType(Kind) {
  // Size is returned in bits
  Size relocSize = TargetRelocator->getSize(Kind) / 8;
  ASSERT(relocSize <= sizeof(TargetData), "unexpected relocation size.");
  if (relocSize != 0)
    Location->memcpy(&TargetData, relocSize);
}

Relocation::~Relocation() = default;

Relocation::Address Relocation::place(Module &M,
                                      const LinkerConfig &Config) const {
  Address SectionAddress = getTargetRef()->getOutputELFSection()->getAddr();
  return SectionAddress + getTargetRef()->getOutputOffset(M, Config);
}

Relocation::Address Relocation::symValue(Module &M,
                                         const LinkerConfig &Config) const {
  const ELFSection *section = nullptr;
  const FragmentRef *fragRef = nullptr;
  ResolveInfo *info = getSymInfo();

  if (!info || info->getOutputSymbol()->hasFragRef()) {
    FragmentRef *ReplacementRef = targetFragRef();
    if (ReplacementRef)
      fragRef = ReplacementRef;
    else
      fragRef = info->getOutputSymbol()->getFragRef();
    section = fragRef->getOutputELFSection();
  }

  // If symbol type is TLS, then only offset
  if (fragRef && info && info->getType() == ResolveInfo::ThreadLocal)
    ASSERT(0, llvm::Twine("target relocator needs to be called for symbol " +
                          info->getName())
                  .str());

  bool isAllocSection = section ? section->isAlloc() : false;

  // If allocatable section, value => (address + offset)
  if (isAllocSection)
    return section->getAddr() + fragRef->getOutputOffset(M, Config);

  // If non allocatable section, value => (offset)
  if (section && !isAllocSection)
    return fragRef->getOutputOffset(M, Config);

  return info->getOutputSymbol()->getValue();
}

Relocation::Address Relocation::symOffset(Module &M,
                                          const LinkerConfig &Config) const {
  const ELFSection *section = nullptr;
  const FragmentRef *fragRef = nullptr;
  ResolveInfo *info = getSymInfo();

  if (info->getOutputSymbol()->hasFragRef()) {
    FragmentRef *ReplacementRef = targetFragRef();
    if (ReplacementRef)
      fragRef = ReplacementRef;
    else
      fragRef = info->getOutputSymbol()->getFragRef();
    section = fragRef->getOutputELFSection();
  }

  bool isAllocSection = section ? section->isAlloc() : false;

  // If allocatable section, value => (address + offset)
  if (isAllocSection)
    return (fragRef->getOutputOffset(M, Config) + getAddend());

  // If non allocatable section, value => (offset)
  if (section && !isAllocSection)
    return fragRef->getOutputOffset(M, Config);

  return info->getOutputSymbol()->getValue();
}

ELFSection *Relocation::targetSection() const {
  ResolveInfo *info = getSymInfo();
  if (!info || !info->getOutputSymbol() ||
      !info->getOutputSymbol()->getFragRef())
    return nullptr;
  FragmentRef *fragRef = targetFragRef();
  if (!fragRef)
    fragRef = info->getOutputSymbol()->getFragRef();
  Fragment *F = fragRef->getFragment();
  if (!F)
    return nullptr;
  return F->getOwningSection();
}

ELFSection *Relocation::outputSection() const {
  ResolveInfo *info = getSymInfo();
  if (info->getOutputSymbol()->hasFragRef())
    return (info->getOutputSymbol()->getFragRef()->getOutputELFSection());
  return nullptr;
}

std::string Relocation::getSourcePath(const GeneralOptions &Options) const {
  return getFragmentPath(nullptr, getTargetRef()->getFragment(), Options);
}

std::string Relocation::getTargetPath(const GeneralOptions &Options) const {
  return getFragmentPath(
      nullptr, getSymInfo()->getOutputSymbol()->getFragRef()->getFragment(),
      Options);
}

ELFSegment *Relocation::getTargetSegment() const {
  Fragment *frag = getSymInfo()->getOutputSymbol()->getFragRef()->getFragment();
  ELFSection *S = frag->getOutputELFSection();
  if (!S)
    return nullptr;
  return S->getOutputSection()->getLoadSegment();
}

std::string Relocation::getFragmentPath(ResolveInfo *SymInfo, Fragment *Frag,
                                        const GeneralOptions &Options) {
  if (SymInfo && SymInfo->isCommon())
    return llvm::Twine(
               SymInfo->getResolvedOrigin()->getInput()->decoratedPath() +
               llvm::Twine("[COMMON]"))
        .str();
  // FIXME: Need to handle true linker internal sections
  if (Frag && Frag->getOwningSection()) {
    std::string decoratedPath;
    ELFSection *S = Frag->getOwningSection();
    // Use old file name if available. It is required to show the actual
    // originating file name in case of LTO inputs.
    if (S->getOldInputFile())
      decoratedPath = S->getOldInputFile()->getInput()->decoratedPath(
          /*showAbsolute=*/false);
    else if (S->getInputFile())
      decoratedPath =
          S->getInputFile()->getInput()->decoratedPath(/*showAbsolute=*/false);
    if (!decoratedPath.empty())
      return llvm::Twine(decoratedPath + llvm::Twine("[") +
                         getSectionName(Frag->getOwningSection(), Options) +
                         llvm::Twine("]"))
          .str();
  }
  if (SymInfo && (SymInfo != ResolveInfo::null()))
    return SymInfo->getResolvedOrigin()->getInput()->decoratedPath(0);
  return "(Not Applicable)";
}

static std::string getLocation(FragmentRef *Ref, const LinkerConfig &Config) {
  if (!Ref)
    return "";
  if (Fragment *F = Ref->getFragment())
    if (ELFSection *S = F->getOwningSection())
      return S->getLocation(Ref->getOffset(), Config.getOptions());
  return "";
}

// Returns the text following "references " in the overflow diagnostic, naming
// where the referenced symbol is defined.
static std::string getReferenceClause(const Relocation &Reloc, Relocator &R,
                                      const std::string &SymName) {
  ResolveInfo *Info = Reloc.getSymInfo();

  // Section symbols carry no useful origin, and an undefined symbol's origin is
  // just the referencing file: name the symbol alone.
  if (!Info || Info == ResolveInfo::null() || Info->isSection() ||
      Info->isUndef())
    return "'" + SymName + "'";

  InputFile *Origin = Info->getResolvedOrigin();
  if (!Origin || Origin->isInternal() || !Origin->getInput())
    return "linker internal symbol '" + SymName + "'";

  if (Origin->getInput()->isDefSym())
    return "'--defsym " + SymName + "'";

  std::string DefinedIn;
  if (const Assignment *A =
          R.getModule().getAssignmentForSymbol(Info->getName()))
    if (A->getInputFileInContext() == Origin)
      DefinedIn = A->getContextWithLineNumber();
  if (DefinedIn.empty())
    DefinedIn = Origin->getInput()->decoratedPath();

  return DefinedIn + "('" + SymName + "')";
}

template <typename ValueT>
static void raiseOverflow(const Relocation &Reloc, Relocator &R,
                          const LinkerConfig &Config, ValueT Value, ValueT Min,
                          ValueT Max) {
  std::string Location = getLocation(Reloc.getTargetRef(), Config);
  std::string SymName =
      Relocation::getSymbolName(Reloc.getSymInfo(), R.doDeMangle());
  std::string Reference = getReferenceClause(Reloc, R, SymName);
  Config.getDiagEngine()->raise(Diag::result_overflow_moreinfo)
      << Location << R.getName(Reloc.getType()) << Value << Min << Max
      << Reference;
  ASSERT(!Location.empty(), "expected a section location.");
}

void Relocation::issueSignedOverflow(Relocator &R, const LinkerConfig &Config,
                                     int64_t Value, int64_t Min,
                                     int64_t Max) const {
  raiseOverflow(*this, R, Config, Value, Min, Max);
}

void Relocation::issueUnsignedOverflow(Relocator &R, const LinkerConfig &Config,
                                       uint64_t Value, uint64_t Min,
                                       uint64_t Max) const {
  raiseOverflow(*this, R, Config, Value, Min, Max);
}

bool Relocation::issueUnencodableImmediate(Relocator &R,
                                           const LinkerConfig &Config,
                                           int64_t Imm) const {
  std::string Location = getLocation(getTargetRef(), Config);
  Config.raise(Diag::error_unencodable_imm)
      << Location << Imm << R.getName(getType())
      << getSymbolName(getSymInfo(), R.doDeMangle());
  ASSERT(!Location.empty(), "expected a section location.");
  return false;
}

bool Relocation::apply(Relocator &TargetRelocator, const LinkerConfig &Config) {
  // Issue undefined references for section magic symbols here
  TargetRelocator.issueUndefRefForMagicSymbol(*this);

  Module &module = TargetRelocator.getModule();
  if (getSymInfo() && module.getPrinter()->traceSym() &&
      Config.getOptions().traceSymbol(*getSymInfo())) {
    Config.raise(Diag::apply_relocation)
        << getSymInfo()->getNameData()
        << llvm::utohexstr(place(module, Config),
                           /*LowerCase*/ true);
  }

  Relocator::Result result = TargetRelocator.applyRelocation(*this);
  DiagnosticEngine *DiagEngine = Config.getDiagEngine();
  const GeneralOptions &options = Config.getOptions();
  switch (result) {
  case Relocator::OK: {
    // do nothing
    return true;
  }

  case Relocator::Overflow:
    return false;

  case Relocator::BadImm:
    return false;

  case Relocator::BadReloc: {
    DiagEngine->raise(Diag::result_badreloc_moreinfo)
        << TargetRelocator.getName(getType())
        << getSymbolName(getSymInfo(), TargetRelocator.doDeMangle())
        << getFragmentPath(nullptr, getTargetRef()->getFragment(), options)
        << getFragmentPath(getSymInfo(),
                           getSymInfo()->getOutputSymbol()->hasFragRef()
                               ? getSymInfo()
                                     ->getOutputSymbol()
                                     ->getFragRef()
                                     ->getFragment()
                               : nullptr,
                           options);
    return false;
  }
  case Relocator::Unsupport: {
    DiagEngine->raise(Diag::unsupported_relocation_moreinfo)
        << TargetRelocator.getName(getType())
        << getSymbolName(getSymInfo(), TargetRelocator.doDeMangle())
        << getFragmentPath(nullptr, getTargetRef()->getFragment(), options)
        << getFragmentPath(getSymInfo(),
                           getSymInfo()->getOutputSymbol()->hasFragRef()
                               ? getSymInfo()
                                     ->getOutputSymbol()
                                     ->getFragRef()
                                     ->getFragment()
                               : nullptr,
                           options);
    return false;
  }
  case Relocator::Unknown: {
    DiagEngine->raise(Diag::unknown_relocation_moreinfo)
        << TargetRelocator.getName(getType())
        << getSymbolName(getSymInfo(), TargetRelocator.doDeMangle())
        << getFragmentPath(nullptr, getTargetRef()->getFragment(), options)
        << getFragmentPath(getSymInfo(),
                           getSymInfo()->getOutputSymbol()->hasFragRef()
                               ? getSymInfo()
                                     ->getOutputSymbol()
                                     ->getFragRef()
                                     ->getFragment()
                               : nullptr,
                           options);
    return false;
  }
  } // end of switch
  return false;
}

void Relocation::setType(Type Kind) { RelocType = Kind; }

void Relocation::setAddend(Address Value) { Addend = Value; }

void Relocation::setSymInfo(ResolveInfo *Info) { SymbolInfo = Info; }

void Relocation::setTargetData(DWord Data) { TargetData = Data; }

void Relocation::modifyRelocationFragmentRef(FragmentRef *FragRef) {
  if (!FragRef)
    return;
  ReplacementFragmentRefs[this] = FragRef;
}

FragmentRef *Relocation::targetFragRef() const {
  auto it = ReplacementFragmentRefs.find(this);
  if (it == ReplacementFragmentRefs.end())
    return nullptr;
  return it->second;
}

Relocation::Size Relocation::size(Relocator &TargetRelocator) const {
  return TargetRelocator.getSize(getType());
}

// Pass diagnostic engine here as argument.
void Relocation::updateAddend(Module &M, const LinkerConfig &Config) {
  ResolveInfo *info = getSymInfo();
  // Update value keep in addend if we meet a section symbol
  if (info->getType() == ResolveInfo::Section) {
    uint32_t offset =
        info->getOutputSymbol()->getFragRef()->getOutputOffset(M, Config);
    setAddend(getAddend() + offset);
  }
}

bool Relocation::shouldUsePLTAddr() const {
  return getSymInfo()->isGlobal() &&
         (getSymInfo()->reserved() & Relocator::ReservePLT) != 0x0;
}

size_t Relocation::getOffset() const { return getTargetRef()->getOffset(); }

std::string Relocation::getSymbolName(const ResolveInfo *R, bool DoDeMangle) {
  return R->getDecoratedName(DoDeMangle);
}

std::string Relocation::getSectionName(const ELFSection *S,
                                       const GeneralOptions &Options) {
  if (!S)
    return "";
  if (S->isRelocationKind())
    S = S->getLink();
  return S->getDecoratedName(Options);
}

bool Relocation::isMergeKind() const {
  FragmentRef *Target = targetFragRef()
                            ? targetFragRef()
                            : getSymInfo()->getOutputSymbol()->getFragRef();
  return Target && Target->getFragment() &&
         (Target->getFragment()->getOwningSection()->getFlags() &
          llvm::ELF::SHF_MERGE);
}
