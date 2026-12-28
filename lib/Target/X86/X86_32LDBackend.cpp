//===- X86_32LDBackend.cpp-----------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#include "X86_32LDBackend.h"
#include "X86_32GOT.h"
#include "X86_32Relocator.h"
#include "X86_32StandaloneInfo.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "llvm/BinaryFormat/ELF.h"

namespace eld {
X86_32LDBackend::X86_32LDBackend(LinkerConfig &Config, Module &LinkModule,
                                 X86_32Info *Info)
    : GNULDBackend(Config, LinkModule, Info) {}

X86_32LDBackend::~X86_32LDBackend() = default;

Relocator *X86_32LDBackend::getRelocator() const {
  assert(TargetRelocator != nullptr);
  return TargetRelocator;
}

Relocation::Type X86_32LDBackend::getCopyRelType() const {
  return llvm::ELF::R_386_COPY;
}

bool X86_32LDBackend::initRelocator() {
  if (TargetRelocator == nullptr)
    TargetRelocator = make<X86_32Relocator>(*this, getConfig(), getModule());
  return true;
}

void X86_32LDBackend::initTargetSections(ObjectBuilder &) {}

void X86_32LDBackend::initDynamicSections(InputFile &Input) {
  // i386 dynamic relocations use 8-byte Elf32_Rel records with two 4-byte
  // fields.
  GNULDBackend::initDynamicSections(Input, {llvm::ELF::SHT_REL, 4, 4, 4, 4});
}

void X86_32LDBackend::ensureGOTPLT0() {
  if (getGOTPLT0Entry())
    return;

  if (!getGOTPLT()->hasFragments())
    setGOTPLT0Entry(X86_32GOTPLT0::Create(getGOTPLT(), &getModule()));
}

void X86_32LDBackend::ensureGOTBaseRelocations() {
  HasGOTBaseRelocations = true;
  ensureGOTPLT0();
  // R_386_GOTPC refers to this linker-defined symbol directly. Define it
  // while scanning, before scanRelocation checks for undefined symbols.
  if (!getGOTSymbol() && !defineGOTSymbol())
    getModule().setFailure(true);
}

void X86_32LDBackend::initTargetSymbols() {
  // _GLOBAL_OFFSET_TABLE_ is created by ensureGOTBaseRelocations() only after
  // scanning identifies a supported GOT-base relocation. Creating it here
  // would expose the symbol for links that do not use the i386 GOT base.
}

bool X86_32LDBackend::defineGOTSymbol() {
  if (getGOTSymbol())
    return true;
  X86_32GOTPLT0 *Entry = getGOTPLT0Entry();
  if (!Entry)
    return false;

  constexpr const char *GOTSymbolName = "_GLOBAL_OFFSET_TABLE_";
  InputFile *GOTInput = Entry->getOwningSection()->getInputFile();
  FragmentRef *GOTRef = make<FragmentRef>(*Entry, 0);
  LDSymbol *NewSymbol =
      getModule()
          .getIRBuilder()
          ->addSymbol<IRBuilder::Force, IRBuilder::Resolve>(
              GOTInput, GOTSymbolName, ResolveInfo::Object, ResolveInfo::Define,
              ResolveInfo::Local, 0, 0, GOTRef, ResolveInfo::Hidden);

  GOTSymbol = NewSymbol;
  if (!NewSymbol)
    return false;

  NewSymbol->setShouldIgnore(false);
  if (getConfig().getOptions().isSymbolTracingRequested() &&
      getConfig().getOptions().traceSymbol(GOTSymbolName))
    getConfig().raise(Diag::target_specific_symbol) << GOTSymbolName;
  return true;
}

// Bind _GLOBAL_OFFSET_TABLE_ to the address of the GOT base once layout has
// assigned final section addresses. The minimal i386 backend uses the
// GOTPLT0 fragment as the GOT base for R_386_GOTOFF/R_386_GOTPC in both static
// and shared final links.
bool X86_32LDBackend::finalizeTargetSymbols() {
  if (getConfig().isLinkPartial() || !hasGOTBaseRelocations())
    return true;

  LDSymbol *GOTSymbol = getGOTSymbol();
  X86_32GOTPLT0 *Entry = getGOTPLT0Entry();
  if (!GOTSymbol || !Entry)
    return false;

  GOTSymbol->setValue(Entry->getAddr(getConfig().getDiagEngine()));
  return true;
}

void X86_32LDBackend::initializeAttributes() {
  getInfo().initializeAttributes(getModule().getIRBuilder()->getInputBuilder());
}

GNULDBackend *createX86_32LDBackend(LinkerConfig &Config, Module &LinkModule) {
  return make<X86_32LDBackend>(Config, LinkModule,
                               make<X86_32StandaloneInfo>(Config));
}

} // namespace eld
