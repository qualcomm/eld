//===- EhFrameHdrFragment.cpp----------------------------------------------===//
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

#include "eld/Fragment/EhFrameHdrFragment.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/EhFrameFragment.h"
#include "eld/Readers/EhFrameHdrSection.h"
#include "eld/Readers/EhFrameSection.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/Support/Endian.h"
#include <algorithm>
#include <tuple>

using namespace eld;

//
// EhFrameHdr
//
EhFrameHdrFragment::EhFrameHdrFragment(EhFrameHdrSection *Section,
                                       bool CreateTable, bool Is64Bit)
    : Fragment(Fragment::EhFrameHdr, Section, Section->getAddrAlign()),
      Is64Bit(Is64Bit), CreateTable(CreateTable) {}

const std::string EhFrameHdrFragment::getName() const { return "EhFrameHdr"; }

size_t EhFrameHdrFragment::getSize() const {
  EhFrameHdrSection *S =
      llvm::dyn_cast<eld::EhFrameHdrSection>(getOwningSection());
  if (!shouldCreateTable())
    return S->sizeOfHeader();
  return S->sizeOfHeader() + S->getNumFDE() * 8;
}

void EhFrameHdrFragment::dump(llvm::raw_ostream &OS) {
  auto *Hdr = llvm::dyn_cast<eld::EhFrameHdrSection>(getOwningSection());
  if (!Hdr)
    return;

  OS << "#\tHdr";
  if (hasOffset()) {
    OS << "\tout=0x";
    OS.write_hex(getOffset());
  } else {
    OS << "\tout=<unassigned>";
  }
  OS << "\tsize=0x";
  OS.write_hex(getSize());
  OS << "\theader=0x";
  OS.write_hex(Hdr->sizeOfHeader());
  OS << "\ttable=" << (shouldCreateTable() ? "on" : "off");
  OS << "\tis64=" << (Is64Bit ? "true" : "false");
  OS << "\tCIE=" << Hdr->getNumCIE();
  OS << "\tFDE=" << Hdr->getNumFDE();
  OS << "\n";

  // Mirror the encodings used by emit().
  OS << "#\tEnc"
     << "\tversion=1"
     << "\teh_frame_ptr=pcrel|sdata4"
     << "\tfde_count=" << (shouldCreateTable() ? "udata4" : "omit")
     << "\tfde_table=" << (shouldCreateTable() ? "datarel|sdata4" : "omit")
     << "\n";

  if (Hdr->getEhFrames().empty())
    return;

  const EhFrameFragment *First = Hdr->getEhFrames().front();
  if (First && First->getOwningSection()) {
    OS << "#\tFirstEhFrame\t" << First->getOwningSection()->getName() << "\n";
  }

  size_t Index = 0;
  for (const EhFrameFragment *EhF : Hdr->getEhFrames()) {
    if (!EhF || !EhF->getOwningSection())
      continue;
    OS << "#\tEhFrame[" << Index++ << "]\t"
       << EhF->getOwningSection()->getName();
    OS << "\tCIE=" << EhF->getCIEs().size();
    size_t TotalFDE = 0;
    for (const EhFrameCIE *C : EhF->getCIEs())
      TotalFDE += C ? C->getNumFDE() : 0;
    OS << "\tFDE=" << TotalFDE;
    OS << "\n";
  }
}

EhFrameHdrFragment::~EhFrameHdrFragment() = default;

eld::Expected<void> EhFrameHdrFragment::emit(MemoryRegion &Mr, Module &M,
                                             const LinkerConfig &Config) {
  std::vector<FdeData> Fdes;
  uint8_t *Buf = Mr.begin() +
                 getOwningSection()->getOutputELFSection()->getOffset() +
                 getOffset(Config.getDiagEngine());
  Buf[0] = 1;
  Buf[1] = llvm::dwarf::DW_EH_PE_pcrel | llvm::dwarf::DW_EH_PE_sdata4;

  if (shouldCreateTable()) {
    Fdes = getFdeData(Mr.begin(), Config.getDiagEngine());
    Buf[2] = llvm::dwarf::DW_EH_PE_udata4;
    Buf[3] = llvm::dwarf::DW_EH_PE_datarel | llvm::dwarf::DW_EH_PE_sdata4;
  } else {
    Buf[2] = llvm::dwarf::DW_EH_PE_omit;
    Buf[3] = llvm::dwarf::DW_EH_PE_omit;
  }

  EhFrameHdrSection *S =
      llvm::dyn_cast<eld::EhFrameHdrSection>(getOwningSection());
  if (!S->getNumCIE())
    return {};

  llvm::support::endian::write32le(
      Buf + 4, S->getEhFrames()
                       .front()
                       ->getOwningSection()
                       ->getOutputELFSection()
                       ->getAddr() -
                   getOwningSection()->getOutputELFSection()->getAddr() - 4);
  llvm::support::endian::write32le(Buf + 8, Fdes.size());
  Buf += 12;

  for (FdeData &Fde : Fdes) {
    llvm::support::endian::write32le(Buf, Fde.PcRel);
    llvm::support::endian::write32le(Buf + 4, Fde.FdeVARel);
    Buf += 8;
  }
  return {};
}

std::vector<EhFrameHdrFragment::FdeData>
EhFrameHdrFragment::getFdeData(uint8_t *Data, DiagnosticEngine *DiagEngine) {
  std::vector<FdeData> Ret;
  uint64_t VA = getOwningSection()->getOutputELFSection()->getAddr();
  auto *Hdr = llvm::dyn_cast<eld::EhFrameHdrSection>(getOwningSection());
  for (const EhFrameFragment *EhF : Hdr->getEhFrames()) {
    for (EhFrameCIE *CIE : EhF->getCIEs()) {
      uint8_t Enc = CIE->getFdeEncoding(*EhF, Is64Bit, DiagEngine);
      for (FDEPiece *FDE : CIE->getFDEs()) {
        uint64_t PC = getFdePc(Data, *EhF, FDE, Enc, DiagEngine);
        uint64_t FdeVA =
            EhF->getOwningSection()->getOutputELFSection()->getAddr() +
            FDE->getFDE().getOutputOffset();
        // With noinhbit-exec there may be an issue that the VA might not fit,
        // just because the symbol is not resolved.
        if (!llvm::isInt<32>(PC - VA)) {
          DiagEngine->raise(Diag::eh_frame_read_warn)
              << "PC Offset is too large in " +
                     std::string(EhF->getOwningSection()->getName())
              << EhF->getOwningSection()
                     ->getInputFile()
                     ->getInput()
                     ->decoratedPath();
        }
        Ret.push_back({uint32_t(PC - VA), uint32_t(FdeVA - VA),
                       hasEmptyRange(Data, *EhF, FDE, Enc, DiagEngine)});
      }
    }
  }

  // Sort the FDE list by their PC and uniqueify. Usually there is only
  // one FDE for a PC (i.e. function), but if ICF merges two functions
  // into one, there can be more than one FDEs pointing to the address.
  // An empty function shares its address with the function that follows it.
  // Its FDE covers no PC, so sort it last and keep the other one.
  auto Less = [](const FdeData &A, const FdeData &B) {
    return std::tie(A.PcRel, A.HasEmptyRange) <
           std::tie(B.PcRel, B.HasEmptyRange);
  };

  std::stable_sort(Ret.begin(), Ret.end(), Less);
  auto Eq = [](const FdeData &A, const FdeData &B) {
    return A.PcRel == B.PcRel;
  };

  Ret.erase(std::unique(Ret.begin(), Ret.end(), Eq), Ret.end());

  return Ret;
}

uint64_t EhFrameHdrFragment::readFdeAddr(uint8_t *Buf, int Size,
                                         DiagnosticEngine *DiagEngine) {
  switch (Size) {
  case llvm::dwarf::DW_EH_PE_udata2:
    return llvm::support::endian::read16le(Buf);
  case llvm::dwarf::DW_EH_PE_sdata2:
    return (int16_t)llvm::support::endian::read16le(Buf);
  case llvm::dwarf::DW_EH_PE_udata4:
    return llvm::support::endian::read32le(Buf);
  case llvm::dwarf::DW_EH_PE_sdata4:
    return (int32_t)llvm::support::endian::read32le(Buf);
  case llvm::dwarf::DW_EH_PE_udata8:
  case llvm::dwarf::DW_EH_PE_sdata8:
    return llvm::support::endian::read64le(Buf);
  case llvm::dwarf::DW_EH_PE_absptr:
    if (Is64Bit)
      return llvm::support::endian::read64le(Buf);
    else
      return llvm::support::endian::read32le(Buf);
  }
  DiagEngine->raise(Diag::eh_frame_read_error) << "unsupported"
                                               << "eh_frame_hdr";
  return 0;
}

// Returns the VA to which a given FDE (on a mmap'ed buffer) is applied to.
// We need it to create .eh_frame_hdr section.
uint64_t EhFrameHdrFragment::getFdePc(uint8_t *Buf, const EhFrameFragment &EhF,
                                      FDEPiece *F, uint8_t Enc,
                                      DiagnosticEngine *DiagEngine) {
  // The starting address to which this FDE applies is
  // stored at FDE + 8 byte.
  ELFSection *S = EhF.getOwningSection()->getOutputELFSection();
  size_t FdeOff = F->getFDE().getOutputOffset();
  size_t Off = S->getOffset() + FdeOff + 8;
  uint64_t Addr = readFdeAddr(Buf + Off, Enc & 0xf, DiagEngine);
  if ((Enc & 0x70) == llvm::dwarf::DW_EH_PE_absptr)
    return Addr;
  if ((Enc & 0x70) == llvm::dwarf::DW_EH_PE_pcrel) {
    if (Is64Bit)
      return (int64_t)Addr + S->getAddr() + FdeOff + 8;
    return (int32_t)Addr + S->getAddr() + FdeOff + 8;
  }
  return 0;
}

// Returns true if the PC range of the FDE is zero. The range follows the
// starting address and has the same size.
bool EhFrameHdrFragment::hasEmptyRange(uint8_t *Buf, const EhFrameFragment &EhF,
                                       FDEPiece *F, uint8_t Enc,
                                       DiagnosticEngine *DiagEngine) {
  size_t Size = F->getFDE().getAugPSize(Enc, Is64Bit, DiagEngine);
  if (!Size || F->getSize() < 8 + 2 * Size)
    return false;
  ELFSection *S = EhF.getOwningSection()->getOutputELFSection();
  size_t Off = S->getOffset() + F->getFDE().getOutputOffset() + 8 + Size;
  return readFdeAddr(Buf + Off, Enc & 0xf, DiagEngine) == 0;
}
