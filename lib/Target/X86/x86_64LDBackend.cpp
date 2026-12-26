//===- x86_64LDBackend.cpp-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
#include "x86_64LDBackend.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Fragment/RegionFragment.h"
#include "eld/Fragment/Stub.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Object/ObjectBuilder.h"
#include "eld/Object/ObjectLinker.h"
#include "eld/Support/MemoryArea.h"
#include "eld/Support/RegisterTimer.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/Target/ELFDynamic.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "x86_64Relocator.h"
#include "x86_64StandaloneInfo.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/Endian.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/TargetParser/Host.h"
#include <limits>

using namespace eld;
using namespace llvm;

//===----------------------------------------------------------------------===//
// x86_64LDBackend
//===----------------------------------------------------------------------===//
x86_64LDBackend::x86_64LDBackend(LinkerConfig &Config, Module &LinkModule,
                                 x86_64Info *Info)
    : GNULDBackend(Config, LinkModule, Info) {}

x86_64LDBackend::~x86_64LDBackend() = default;

bool x86_64LDBackend::initRelocator() {
  if (nullptr == TargetRelocator)
    TargetRelocator = make<x86_64Relocator>(*this, getConfig(), getModule());
  return true;
}

Relocator *x86_64LDBackend::getRelocator() const {
  assert(nullptr != TargetRelocator);
  return TargetRelocator;
}

Relocation::Type x86_64LDBackend::getCopyRelType() const {
  return llvm::ELF::R_X86_64_COPY;
}

unsigned int
x86_64LDBackend::getTargetSectionOrder(const ELFSection &Section) const {
  return SHO_UNDEFINED;
}

void x86_64LDBackend::initTargetSections(ObjectBuilder &Builder) {}

void x86_64LDBackend::initDynamicSections(InputFile &InputFile) {
  GNULDBackend::initDynamicSections(InputFile,
                                    {llvm::ELF::SHT_RELA, 8, 8, 8, 16});
}

void x86_64LDBackend::initTargetSymbols() {
  if (getConfig().isLinkPartial())
    return;

  LDSymbol *Symbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              getModule().getInternalInput(Module::Script), "___end",
              ResolveInfo::NoType, ResolveInfo::Define, ResolveInfo::Absolute,
              0x0, // size
              0x0, // value
              FragmentRef::null());
  setEndOfImageSymbol(Symbol);
  if (Symbol)
    Symbol->setShouldIgnore(false);
}

bool x86_64LDBackend::initBRIslandFactory() { return true; }

bool x86_64LDBackend::initStubFactory() { return true; }

x86_64LDBackend::GOTPCRELXOpcode
x86_64LDBackend::getGOTPCRELXOpcode(uint8_t Op, uint8_t Modrm) const {
  if (Op == 0x8b)
    return GOTPCRELXOpcode::MOV;
  if (Op == 0xff && Modrm == 0x15)
    return GOTPCRELXOpcode::CALL;
  if (Op == 0xff && Modrm == 0x25)
    return GOTPCRELXOpcode::JMP;
  return GOTPCRELXOpcode::Unknown;
}

bool x86_64LDBackend::isGOTPCRELXRelaxable(const Relocation *Reloc) const {
  // Partial links have no final layout, so relaxation is not possible; keep
  // the GOT slot and let the final link decide.
  if (getConfig().isLinkPartial())
    return false;
  if (Reloc->getType() != llvm::ELF::R_X86_64_GOTPCRELX)
    return false;
  // GNU as may emit GOTPCRELX with addend != -4. Such an instruction does not
  // load the full GOT entry (e.g. movl x@GOTPCREL+4(%rip) loads the high 32
  // bits), so it cannot be relaxed. Matches lld's adjustGotPcExpr.
  if (static_cast<int64_t>(Reloc->getAddend()) != -4)
    return false;
  const ResolveInfo *rsym = Reloc->getSymInfo();
  // IFUNC symbols must retain their GOT slot: the IRELATIVE resolver runs at
  // load time and deposits the selected implementation's address there.
  // Relaxing to a PC-relative access would bypass that resolution. Note a
  // hidden/local IFUNC is non-preemptible, so the isIFunc() check is not
  // redundant with isSymbolPreemptible().
  if (isSymbolPreemptible(*rsym) || rsym->isIFunc())
    return false;
  auto *RF =
      llvm::dyn_cast<RegionFragment>(Reloc->getTargetRef()->getFragment());
  if (!RF)
    return false;
  uint32_t offset = Reloc->getTargetRef()->getOffset();
  // The opcode and ModR/M byte sit at offset-2 and offset-1 relative to the
  // displacement field. A corrupt or hand-crafted object could place the
  // relocation at offset 0 or 1, making those reads out-of-bounds.
  if (offset < 2)
    return false;
  // The two bytes preceding the 4-byte displacement hold the opcode and,
  // for CALL/JMP, the ModR/M byte. Only MOV/CALL/JMP are relaxable.
  const uint8_t *loc =
      reinterpret_cast<const uint8_t *>(RF->getRegion().data()) + offset;
  uint8_t op = loc[-2];
  uint8_t modrm = loc[-1];
  return getGOTPCRELXOpcode(op, modrm) != GOTPCRELXOpcode::Unknown;
}

bool x86_64LDBackend::shouldIgnoreRelocSync(Relocation *Reloc) const {
  return isGOTPCRELXRelaxCandidate(Reloc);
}

eld::Expected<void>
x86_64LDBackend::postProcessing(llvm::FileOutputBuffer &Output) {
  ELDEXP_RETURN_DIAGENTRY_IF_ERROR(GNULDBackend::postProcessing(Output));

  // Relaxation rewrites bytes in the laid-out output image; it is not
  // applicable to partial links, which have no final layout.
  if (getConfig().getOptions().getRelax() && !getConfig().isLinkPartial())
    ELDEXP_RETURN_DIAGENTRY_IF_ERROR(doRelax(Output));

  return {};
}

eld::Expected<void> x86_64LDBackend::doRelax(llvm::FileOutputBuffer &Output) {
  uint8_t *buf = Output.getBufferStart();
  // The scan phase already identified every relaxation candidate (skipping
  // debug relocations and internal files, which never carry a relaxable
  // relocation). Iterate that cached set instead of re-walking all
  // relocations, and dispatch on the relocation type. Future relaxable types
  // (e.g. R_X86_64_REX_GOTPCRELX, TLS relaxations) add a case here.
  for (Relocation *reloc : GOTPCRELXRelaxCandidates) {
    switch (reloc->getType()) {
    case llvm::ELF::R_X86_64_GOTPCRELX:
      ELDEXP_RETURN_DIAGENTRY_IF_ERROR(relaxGOTPCRELXReloc(reloc, buf));
      break;
    default:
      // Only relaxable types are recorded as candidates; skip anything else.
      break;
    }
  }
  return {};
}

eld::Expected<void> x86_64LDBackend::relaxGOTPCRELXReloc(Relocation *Reloc,
                                                         uint8_t *Buf) {
  // Only RegionFragment relocations are recorded as relaxation candidates
  // (isGOTPCRELXRelaxable requires a RegionFragment), so this cast must
  // succeed.
  auto *RF =
      llvm::dyn_cast<RegionFragment>(Reloc->getTargetRef()->getFragment());
  assert(RF && "GOTPCRELX relax candidate must reference a RegionFragment");

  uint32_t offset = Reloc->getTargetRef()->getOffset();
  // isGOTPCRELXRelaxable checks offset >= 2 before recording a candidate,
  // so this must hold for every relocation that reaches here.
  assert(offset >= 2 && "GOTPCRELX relax candidate must have offset >= 2");
  // Opcode/ModR/M bytes live just before the 4-byte displacement field.
  const uint8_t *loc =
      reinterpret_cast<const uint8_t *>(RF->getRegion().data()) + offset;

  ResolveInfo *rsym = Reloc->getSymInfo();
  Relocator::Address S = Reloc->symValue(getModule(), getConfig());
  Relocator::DWord A = Reloc->getAddend();
  Relocator::DWord P = Reloc->place(getModule(), getConfig());
  // Relaxed form is a direct PC-relative access: displacement = S + A - P.
  int64_t val = static_cast<int64_t>(S) + static_cast<int64_t>(A) -
                static_cast<int64_t>(P);

  if (!llvm::isInt<32>(val)) {
    // Unlike lld (which relayouts and can fall back to the GOT slot), eld
    // decides relaxability at scan time and has already dropped the GOT slot,
    // so an out-of-range displacement here is a hard error. Report it with the
    // source location and abort the link (matching GNU ld's --no-relax hint).
    std::string location;
    ELFSection *OverflowSect = RF->getOwningSection();
    assert(OverflowSect &&
           "RegionFragment in relax candidate must have an owning section");
    location = OverflowSect->getLocation(offset, getConfig().getOptions());
    return std::make_unique<plugin::DiagnosticEntry>(plugin::DiagnosticEntry(
        Diag::error_x86_gotpcrelx_relax_overflow,
        {std::move(location), "R_X86_64_GOTPCRELX", llvm::itostr(val),
         llvm::itostr(std::numeric_limits<int32_t>::min()),
         llvm::itostr(std::numeric_limits<int32_t>::max()),
         std::string(rsym->getNameData())}));
  }

  FragmentRef::Offset off =
      Reloc->getTargetRef()->getOutputOffset(getModule(), getConfig());
  if (off == (FragmentRef::Offset)-1)
    return {};
  size_t out_off =
      Reloc->getTargetRef()->getOutputELFSection()->getOffset() + off;

  uint8_t op = loc[-2];
  uint8_t modrm = loc[-1];
  const char *kind = nullptr;
  switch (getGOTPCRELXOpcode(op, modrm)) {
  case GOTPCRELXOpcode::MOV:
    // mov foo@GOTPCREL(%rip), reg  ->  lea foo(%rip), reg
    // The GOT-load opcode 0x8b becomes the address-load opcode 0x8d; the
    // ModR/M and displacement encoding are otherwise identical.
    Buf[out_off - 2] = 0x8d;
    llvm::support::endian::write32le(Buf + out_off, static_cast<uint32_t>(val));
    kind = "mov->lea";
    break;
  case GOTPCRELXOpcode::CALL:
    // call *foo@GOTPCREL(%rip)  ->  addr32 call foo
    // The 2-byte "ff 15" indirect call is 6 bytes; the direct "e8 rel32" is
    // 5 bytes, so a 0x67 (addr32) prefix pads it back to 6 bytes.
    Buf[out_off - 2] = 0x67;
    Buf[out_off - 1] = 0xe8;
    llvm::support::endian::write32le(Buf + out_off, static_cast<uint32_t>(val));
    kind = "call->direct";
    break;
  case GOTPCRELXOpcode::JMP:
    // jmp *foo@GOTPCREL(%rip)  ->  jmp foo; nop
    // "ff 25" indirect jmp (6 bytes) becomes "e9 rel32" direct jmp (5 bytes)
    // followed by a 0x90 nop for padding. The displacement shifts one byte
    // earlier (no ModR/M), so it is written at out_off-1 with val+1 to account
    // for the one-byte-shorter instruction prefix.
    Buf[out_off - 2] = 0xe9;
    llvm::support::endian::write32le(Buf + out_off - 1,
                                     static_cast<uint32_t>(val + 1));
    Buf[out_off + 3] = 0x90;
    kind = "jmp->direct";
    break;
  case GOTPCRELXOpcode::Unknown:
    // isGOTPCRELXRelaxable only records MOV/CALL/JMP candidates, so this is
    // not expected; leave the instruction untouched if it is ever reached.
    break;
  }

  if (getModule().getPrinter()->traceRelax()) {
    std::string location;
    ELFSection *TraceSect = RF->getOwningSection();
    assert(TraceSect &&
           "RegionFragment in relax candidate must have an owning section");
    location = TraceSect->getLocation(offset, getConfig().getOptions());
    getConfig().raise(Diag::trace_relax_gotpcrelx)
        << location << kind << rsym->getNameData();
  }

  return {};
}

/// finalizeSymbol - finalize the symbol value
bool x86_64LDBackend::finalizeTargetSymbols() {
  if (getConfig().isLinkPartial())
    return true;

  // Get the pointer to the real end of the image.
  if (LDSymbol *Symbol = getEndOfImageSymbol();
      Symbol && !Symbol->getScriptDefined()) {
    uint64_t ImageEnd = 0;
    for (auto *seg : getELFSegmentTable().getSegmentRange()) {
      if (seg->getType() != llvm::ELF::PT_LOAD)
        continue;
      uint64_t SegSz = seg->getPaddr() + seg->getMemsz();
      if (ImageEnd < SegSz)
        ImageEnd = SegSz;
    }
    alignAddress(ImageEnd, 8);
    Symbol->setValue(ImageEnd + 1);
  }

  return true;
}

void x86_64LDBackend::doPreLayout() {
  if (!getConfig().isLinkPartial()) {
    getRelaPLT()->setSize(getRelaPLT()->getRelocationCount() *
                          getRelaEntrySize());
    getRelaDyn()->setSize(getRelaDyn()->getRelocationCount() *
                          getRelaEntrySize());
    getModule().addOutputSection(getRelaPLT());
    getModule().addOutputSection(getRelaDyn());
  }
}

void x86_64LDBackend::reserveTargetDynamicEntries() {
  getDynamicTable()->reserveOne(llvm::ELF::DT_RELACOUNT);
}

void x86_64LDBackend::applyTargetDynamicEntries() {
  uint32_t RelaCount = 0;
  for (auto &R : getRelaDyn()->getRelocations()) {
    if (R->getType() == llvm::ELF::R_X86_64_RELATIVE)
      RelaCount++;
  }
  getDynamicTable()->applyOne(llvm::ELF::DT_RELACOUNT, RelaCount);
}

// Create GOT entry.
x86_64GOT *x86_64LDBackend::createGOT(GOT::GOTType T, ResolveInfo *R) {

  traceGOTCreation(T, R);
  // If we are creating a GOT, always create a .got.plt.
  if (!getGOTPLT()->hasFragments()) {
    // GOTPLT0 will populate its first 8 bytes with .dynamic address.
    x86_64GOTPLT0::Create(getGOTPLT(), &getModule());
  }

  x86_64GOT *G = nullptr;
  bool GOT = true;
  switch (T) {
  case GOT::Regular:
    G = x86_64GOT::Create(getGOT(), R);
    break;
  case GOT::GOTPLT0:
    G = llvm::dyn_cast<x86_64GOT>(*getGOTPLT()->getFragmentList().begin());
    GOT = false;
    break;
  case GOT::GOTPLTN:
    G = x86_64GOTPLTN::Create(getGOTPLT(), R);
    GOT = false;
    break;
  case GOT::TLS_GD:
    G = x86_64GDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_LD:
    G = x86_64LDGOT::Create(getGOT(), R);
    break;
  case GOT::TLS_IE:
    G = x86_64IEGOT::Create(getGOT(), R);
    break;
  default:
    assert(0);
    break;
  }
  if (R) {
    if (GOT) {
      reportErrorIfGOTIsDiscarded(R);
      recordGOT(R, G);
    } else {
      reportErrorIfGOTPLTIsDiscarded(R);
      recordGOTPLT(R, G);
    }
  }
  return G;
}

// Record GOT entry.
void x86_64LDBackend::recordGOT(ResolveInfo *I, x86_64GOT *G) {
  GOTEntries[I] = G;
}

// Record GOTPLT entry.
void x86_64LDBackend::recordGOTPLT(ResolveInfo *I, x86_64GOT *G) {
  GOTPLTEntries[I] = G;
}

// Find an entry in the GOT.
x86_64GOT *x86_64LDBackend::findEntryInGOT(ResolveInfo *I) const {
  auto Entry = GOTEntries.find(I);
  if (Entry == GOTEntries.end())
    return nullptr;
  return Entry->second;
}

// Create PLT entry.
x86_64PLT *x86_64LDBackend::createPLT(ResolveInfo *R, bool IsIRelative) {
  bool HasNow = getConfig().getOptions().hasNow();
  tracePLTCreation(R);

  reportErrorIfPLTIsDiscarded(R);

  // Create PLT0 if this is the first PLT entry. PLT0 is the common
  // trampoline that all PLTN entries jump to for symbol resolution.
  if (!HasNow && !IsIRelative && !getPLT()->hasFragments()) {
    x86_64PLT0::Create(*getModule().getIRBuilder(),
                       createGOT(GOT::GOTPLT0, nullptr), getPLT(), nullptr,
                       HasNow);
  }
  x86_64PLT *P = x86_64PLTN::Create(*getModule().getIRBuilder(),
                                    createGOT(GOT::GOTPLTN, R), getPLT(), R,
                                    /*BindNow*/ (HasNow || IsIRelative));

  // The relocation index is set before getContent() is called during
  // layout, as it is embedded directly in the PLT entry's instruction bytes.
  x86_64PLTN *pltn = llvm::cast<x86_64PLTN>(P);
  pltn->setRelocIndex(RelaPLTIndex);

  Relocation &rela_entry = *getRelaPLT()->createOneReloc();
  rela_entry.setType(IsIRelative ? llvm::ELF::R_X86_64_IRELATIVE
                                 : llvm::ELF::R_X86_64_JUMP_SLOT);
  rela_entry.setTargetRef(make<FragmentRef>(*P->getGOT(), 0));
  if (IsIRelative) {
    P->getGOT()->setValueType(GOT::SymbolValue);
    if (auto *gpltn = llvm::dyn_cast<x86_64GOTPLTN>(P->getGOT()))
      gpltn->setNoInit(true);
  }
  rela_entry.setSymInfo(R);

  RelaPLTIndex++;

  if (R)
    recordPLT(R, P);
  return P;
}

// Record GOT entry.
void x86_64LDBackend::recordPLT(ResolveInfo *I, x86_64PLT *P) {
  PLTEntries[I] = P;
}

// Find an entry in the GOT.
x86_64PLT *x86_64LDBackend::findEntryInPLT(ResolveInfo *I) const {
  auto Entry = PLTEntries.find(I);
  if (Entry == PLTEntries.end())
    return nullptr;
  return Entry->second;
}

uint64_t x86_64LDBackend::getDefaultTombstoneValue(const Relocation *R) const {
  if (const LDSymbol *Symbol = getEndOfImageSymbol())
    return Symbol->getValue();
  return GNULDBackend::getDefaultTombstoneValue(R);
}

void x86_64LDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

void x86_64LDBackend::setDefaultConfigs() {
  if (getConfig().getOptions().getThreadsEnabled() &&
      !getConfig().isGlobalThreadingEnabled()) {
    getConfig().disableThreadOptions(
        LinkerConfig::EnableThreadsOpt::AllThreads);
  }
}

namespace eld {

//===----------------------------------------------------------------------===//
/// createx86_64LDBackend - the help function to create corresponding
/// x86_64LDBackend
GNULDBackend *createx86_64LDBackend(LinkerConfig &Config, Module &LinkModule) {
  return make<x86_64LDBackend>(Config, LinkModule,
                               make<x86_64StandaloneInfo>(Config));
}

} // namespace eld
