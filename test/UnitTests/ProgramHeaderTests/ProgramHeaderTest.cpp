//===- ProgramHeaderTest.cpp----------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//

#include "eld/Config/LinkerConfig.h"
#include "eld/Core/Linker.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/Input/ZOption.h"
#include "eld/Object/ScriptMemoryRegion.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Script/Expression.h"
#include "eld/Script/MemoryCmd.h"
#include "eld/Script/StrToken.h"
#include "eld/Support/Memory.h"
#include "eld/Target/ELFSegment.h"
#include "eld/Target/ELFSegmentFactory.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/TargetInfo.h"
#include "gtest/gtest.h"

using namespace eld;

namespace {

class FakeTargetInfo final : public TargetInfo {
public:
  explicit FakeTargetInfo(LinkerConfig &Config) : TargetInfo(Config) {}

  uint32_t machine() const override { return llvm::ELF::EM_NONE; }
  std::string getMachineStr() const override { return "fake"; }
  uint64_t getELFFlags() const override { return 0; }

  uint64_t startAddr(bool, bool, bool) const override { return 0x10000; }

  bool needEhdr(Module &, bool, bool IsPhdr) override { return IsPhdr; }
};

class FakeBackend final : public GNULDBackend {
public:
  FakeBackend(LinkerConfig &Config, Module &M, TargetInfo *Info)
      : GNULDBackend(Config, M, Info) {}

  bool finalizeTargetSymbols() override { return true; }
  Relocator *getRelocator() const override { return nullptr; }
  TLSVariant getTLSVariant() const override { return TLSVariant::TLSVariantI; }
  // Currently unused for this test backend.
  uint64_t getTCBSize() const override { return 0; }
  Stub *getBranchIslandStub(Relocation *, int64_t) const override {
    return nullptr;
  }
  bool initRelocator() override { return true; }
  void initTargetSections(ObjectBuilder &) override {}
  void initTargetSymbols() override {}
  size_t getRelEntrySize() override { return 0; }
  size_t getRelaEntrySize() override { return 0; }
  ELFDynamic *getDynamicTable() override { return nullptr; }
  std::size_t PLTEntriesCount() const override { return 0; }
  std::size_t GOTEntriesCount() const override { return 0; }
};

struct Harness {
  DiagnosticEngine *Diag = nullptr;
  LinkerConfig *Config = nullptr;
  LinkerScript *Script = nullptr;
  Module *Mod = nullptr;
  Linker *L = nullptr;
  FakeTargetInfo *Info = nullptr;
  FakeBackend *Backend = nullptr;
};

static Harness createHarness() {
  Harness H;
  H.Diag = make<DiagnosticEngine>(/*useColor=*/false);
  H.Config = make<LinkerConfig>(H.Diag);
  H.Config->getTargetOptions().setTriple("x86_64-unknown-linux-gnu");
  H.Config->getTargetOptions().setBitClass(64);
  H.Config->getTargetOptions().setEndian(TargetOptions::Little);
  H.Config->setOutputKind(LinkerConfig::OutputKind::Executable);
  H.Script = make<LinkerScript>(*H.Config);
  H.Mod = make<Module>(*H.Script, *H.Config, /*layoutInfo=*/nullptr);
  H.L = make<Linker>(*H.Mod, *H.Config);
  EXPECT_TRUE(H.Mod->createInternalInputs());
  H.Info = make<FakeTargetInfo>(*H.Config);
  H.Backend = make<FakeBackend>(*H.Config, *H.Mod, H.Info);
  return H;
}

static ELFSection *addOutputSection(Module &M, llvm::StringRef Name,
                                    uint32_t Type, uint32_t Flags,
                                    uint64_t Size, uint64_t Align) {
  SectionMap &Map = M.getScript().getSectionMap();
  ELFSection *Sec = Map.createELFSection(Name.str(), LinkerSectionKind::Regular,
                                         Type, Flags, 0);
  Sec->setAddrAlign(Align);
  Sec->setSize(Size);
  auto It = Map.insert(Map.end(), Sec);
  Sec->setOutputSection(*It);
  return Sec;
}

static size_t countSegments(const GNULDBackend &B, uint32_t Type) {
  size_t Count = 0;
  for (auto *Seg : B.getELFSegmentTable().getSegments())
    if (Seg->getType() == Type)
      ++Count;
  return Count;
}

static bool segmentContains(const ELFSegment &Seg, llvm::StringRef Name) {
  for (auto *OSE : Seg.getSections())
    if (OSE && OSE->getSection() && OSE->getSection()->getName() == Name)
      return true;
  return false;
}

static uint64_t alignTo(uint64_t Value, uint64_t Align) {
  if (!Align)
    return Value;
  return ((Value + Align - 1) / Align) * Align;
}

static void setOutputSectionLMA(Module &M, LinkerConfig &Config,
                                ELFSection &Sec, uint64_t LMA) {
  auto *OS = Sec.getOutputSection();
  ASSERT_NE(OS, nullptr);
  auto *Expr = make<Integer>(M, Config, Sec.getName().str(), LMA);
  Expr->setContext((Sec.getName() + " LMA").str());
  OS->getProlog().setLMA(Expr);
}

static void setOutputSectionVMA(Module &M, LinkerConfig &Config,
                                ELFSection &Sec, uint64_t Addr) {
  auto *OS = Sec.getOutputSection();
  ASSERT_NE(OS, nullptr);
  auto *Expr = make<Integer>(M, Config, (Sec.getName() + ".vma").str(), Addr);
  Expr->setContext((Sec.getName() + " VMA").str());
  OS->getProlog().OutputSectionVMA = Expr;
}

static MemoryCmd *ensureMemoryCmd(LinkerScript &Script) {
  if (auto *Cmd = Script.getMemoryCommand())
    return Cmd;
  auto *Cmd = make<MemoryCmd>();
  Script.setMemoryCommand(Cmd);
  return Cmd;
}

static ScriptMemoryRegion *
createMemoryRegion(Module &M, LinkerConfig &Config, llvm::StringRef Name,
                   llvm::StringRef Attrs, uint64_t Origin, uint64_t Length) {
  MemoryCmd *Cmd = ensureMemoryCmd(M.getScript());
  auto *NameTok = make<StrToken>(Name.str());
  const StrToken *AttrTok =
      Attrs.empty() ? nullptr : make<StrToken>(Attrs.str());
  auto *OriginExpr = make<Integer>(M, Config, (Name + ".origin").str(), Origin);
  OriginExpr->setContext((Name + " ORIGIN").str());
  auto *LengthExpr = make<Integer>(M, Config, (Name + ".length").str(), Length);
  LengthExpr->setContext((Name + " LENGTH").str());
  auto *Desc =
      make<MemoryDesc>(MemorySpec(NameTok, AttrTok, OriginExpr, LengthExpr));
  static Input *MemInput = nullptr;
  static InputFile *MemFile = nullptr;
  if (!MemInput) {
    MemInput = make<Input>("memory-region-test", Config.getDiagEngine());
    MemInput->setResolvedPath("memory-region-test");
    MemFile = InputFile::create(MemInput, InputFile::GNULinkerScriptKind,
                                Config.getDiagEngine());
  }
  Desc->setInputFileInContext(MemFile);
  Desc->setLineNumberInContext(1);
  Cmd->pushBack(Desc);
  auto Activate = Desc->activate(M, Config);
  EXPECT_TRUE(Activate.has_value());
  auto Region =
      M.getScript().getMemoryRegion(Name, (Name + " region lookup").str());
  EXPECT_TRUE(Region.has_value());
  return Region.value();
}

static void assignRegion(ELFSection &Sec, ScriptMemoryRegion &Region,
                         llvm::StringRef Name) {
  auto *OS = Sec.getOutputSection();
  ASSERT_NE(OS, nullptr);
  auto *Token = make<StrToken>(Name.str());
  OS->getEpilog().setRegion(&Region, Token);
  if (!OS->getEpilog().hasLMARegion() && !OS->getProlog().hasLMA())
    OS->getEpilog().setLMARegion(&Region, Token);
}

static void assignLMARegion(ELFSection &Sec, ScriptMemoryRegion &Region,
                            llvm::StringRef Name) {
  auto *OS = Sec.getOutputSection();
  ASSERT_NE(OS, nullptr);
  OS->getEpilog().setLMARegion(&Region, make<StrToken>(Name.str()));
}

TEST(CreateProgramHeaders, InterpCreatesPhdrAndInterpSegments) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".interp", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/8, /*Align=*/1);
  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *PhdrSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_PHDR);
  ASSERT_NE(PhdrSeg, nullptr);
  EXPECT_TRUE(segmentContains(*PhdrSeg, "__pHdr__"));

  ELFSegment *InterpSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_INTERP);
  ASSERT_NE(InterpSeg, nullptr);
  EXPECT_TRUE(segmentContains(*InterpSeg, ".interp"));
}

TEST(CreateProgramHeaders, ProgramHeadersLoadedWhenInterpPresent) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".interp", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/8, /*Align=*/1);
  addOutputSection(*H.Mod, ".dynamic", llvm::ELF::SHT_DYNAMIC,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/0x30, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *PhdrSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_PHDR);
  ASSERT_NE(PhdrSeg, nullptr);
  EXPECT_TRUE(segmentContains(*PhdrSeg, "__pHdr__"));
  EXPECT_TRUE(H.Backend->isFileHeaderLoaded());
  EXPECT_TRUE(H.Backend->isPHDRSLoaded());
}

TEST(CreateProgramHeaders, DoesNotLoadProgramHeadersWhenUnneeded) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(H.Backend->getELFSegmentTable().find(llvm::ELF::PT_PHDR), nullptr);
  EXPECT_FALSE(H.Backend->isFileHeaderLoaded());
  EXPECT_FALSE(H.Backend->isPHDRSLoaded());
}

TEST(CreateProgramHeaders, DynamicEhFrameSFrameAndRelroSegments) {
  Harness H = createHarness();

  EXPECT_TRUE(H.Config->getOptions().addZOption(ZOption(ZOption::Relro, 0)));
  H.Config->getOptions().setSFrameHdr(true);

  ELFSection *Dynamic =
      addOutputSection(*H.Mod, ".dynamic", llvm::ELF::SHT_DYNAMIC,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/32, /*Align=*/8);
  addOutputSection(*H.Mod, ".eh_frame_hdr", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/16, /*Align=*/4);
  addOutputSection(*H.Mod, ".sframe", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/16, /*Align=*/4);
  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/16, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_DYNAMIC), 1u);
  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_GNU_EH_FRAME), 1u);
  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_GNU_SFRAME), 1u);
  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_GNU_RELRO), 1u);

  const ELFSegment *RelroSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_GNU_RELRO);
  ASSERT_NE(RelroSeg, nullptr);
  EXPECT_TRUE(segmentContains(*RelroSeg, ".dynamic"));

  uint64_t DynamicEnd = Dynamic->getAddr() + Dynamic->getSize();
  EXPECT_GE(Data->getAddr(), DynamicEnd + H.Backend->getABIPageSize());
}

TEST(CreateProgramHeaders, GnuStackFromZExecStack) {
  Harness H = createHarness();

  EXPECT_TRUE(
      H.Config->getOptions().addZOption(ZOption(ZOption::ExecStack, 0)));
  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *StackSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_GNU_STACK);
  ASSERT_NE(StackSeg, nullptr);
  EXPECT_NE(StackSeg->getFlag() & llvm::ELF::PF_X, 0u);
}

TEST(CreateProgramHeaders, GnuStackFromNoteGNUStack) {
  Harness H = createHarness();

  ELFSection *NoteGNUStack =
      addOutputSection(*H.Mod, ".note.GNU-stack", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_EXECINSTR, /*Size=*/1, /*Align=*/1);
  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *StackSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_GNU_STACK);
  ASSERT_NE(StackSeg, nullptr);
  EXPECT_NE(StackSeg->getFlag() & llvm::ELF::PF_X, 0u);

  EXPECT_EQ(NoteGNUStack->getOffset(), 0u);
}

TEST(CreateProgramHeaders, TLSCreatesPTTLS) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE |
                       llvm::ELF::SHF_TLS,
                   /*Size=*/8, /*Align=*/8);
  addOutputSection(*H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE |
                       llvm::ELF::SHF_TLS,
                   /*Size=*/8, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TLSSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TLSSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tdata"));
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tbss"));

  ELFSection *TData = H.Mod->getScript().getSectionMap().find(".tdata");
  ELFSection *TBss = H.Mod->getScript().getSectionMap().find(".tbss");
  ASSERT_NE(TData, nullptr);
  ASSERT_NE(TBss, nullptr);
  auto *TDataLoad =
      H.Backend->getLoadSegmentForOutputSection(TData->getOutputSection());
  auto *TBssLoad =
      H.Backend->getLoadSegmentForOutputSection(TBss->getOutputSection());
  EXPECT_EQ(TDataLoad, TBssLoad);
}

TEST(CreateProgramHeaders, NoteSegmentsReuseWithinSameLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".note.a", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC,
                   /*Size=*/8, /*Align=*/4);
  addOutputSection(*H.Mod, ".note.b", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC,
                   /*Size=*/8, /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_NOTE), 1u);

  const ELFSegment *NoteSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_NOTE);
  ASSERT_NE(NoteSeg, nullptr);
  EXPECT_TRUE(segmentContains(*NoteSeg, ".note.a"));
  EXPECT_TRUE(segmentContains(*NoteSeg, ".note.b"));
}

TEST(CreateProgramHeaders, NoteSegmentsSplitWithNewLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".note.a", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC,
                   /*Size=*/8, /*Align=*/4);
  addOutputSection(*H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);
  addOutputSection(*H.Mod, ".note.b", llvm::ELF::SHT_NOTE, llvm::ELF::SHF_ALLOC,
                   /*Size=*/8, /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_NOTE), 2u);
}

TEST(CreateProgramHeaders, MixProgBitsAndBssCreatesSeparateLoadSegments) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".data1", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);
  addOutputSection(*H.Mod, ".bss1", llvm::ELF::SHT_NOBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);
  addOutputSection(*H.Mod, ".data2", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  std::vector<ELFSegment *> Loads;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments())
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      Loads.push_back(Seg);

  ASSERT_GE(Loads.size(), 2u);
  EXPECT_TRUE(segmentContains(*Loads[0], ".data1"));
  EXPECT_TRUE(segmentContains(*Loads[0], ".bss1"));
  EXPECT_TRUE(segmentContains(*Loads[1], ".data2"));
}

TEST(CreateProgramHeaders, OnlyBssSectionsProduceAtMostOneLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".bss1", llvm::ELF::SHT_NOBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);
  addOutputSection(*H.Mod, ".bss2", llvm::ELF::SHT_NOBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/32, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  std::vector<ELFSegment *> Loads;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments())
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      Loads.push_back(Seg);

  ASSERT_LE(Loads.size(), 1u);
  if (!Loads.empty()) {
    EXPECT_TRUE(segmentContains(*Loads[0], ".bss1"));
    EXPECT_TRUE(segmentContains(*Loads[0], ".bss2"));
  }
}

TEST(CreateProgramHeaders, EmptyAllocSectionsShareLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".empty", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/0, /*Align=*/1);
  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  std::vector<ELFSegment *> Loads;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments())
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      Loads.push_back(Seg);

  ASSERT_EQ(Loads.size(), 1u);
  EXPECT_TRUE(segmentContains(*Loads[0], ".text"));
}

TEST(CreateProgramHeaders, PhysicalAddrEqualsVirtualAddrWithoutLma) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/16, /*Align=*/16);
  addOutputSection(*H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/16, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  ELFSection *Text = H.Mod->getScript().getSectionMap().find(".text");
  ELFSection *Data = H.Mod->getScript().getSectionMap().find(".data");
  ASSERT_NE(Text, nullptr);
  ASSERT_NE(Data, nullptr);

  EXPECT_EQ(Text->getPAddr(), Text->getAddr());
  EXPECT_EQ(Data->getPAddr(), Data->getAddr());
}

TEST(CreateProgramHeaders, NoAllocSectionsProduceNoLoadSegments) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".debug", llvm::ELF::SHT_PROGBITS,
                   /*Flags=*/0, /*Size=*/16, /*Align=*/1);
  addOutputSection(*H.Mod, ".comment", llvm::ELF::SHT_PROGBITS,
                   /*Flags=*/0, /*Size=*/8, /*Align=*/1);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_LOAD), 0u);
}

TEST(CreateProgramHeaders, EmptySectionWithLMAHasNoEffectOnFollowingLoad) {
  Harness H = createHarness();

  ELFSection *EmptyText = addOutputSection(
      *H.Mod, ".empty.text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0,
      /*Align=*/16);
  setOutputSectionLMA(*H.Mod, *H.Config, *EmptyText, 0x20000);

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/0x200, /*Align=*/16);

  EXPECT_TRUE(H.Backend->relax());

  ELFSection *Text = H.Mod->getScript().getSectionMap().find(".text");
  ASSERT_NE(Text, nullptr);
  ASSERT_NE(EmptyText, nullptr);

  EXPECT_NE(EmptyText->getPAddr(), EmptyText->getAddr());
  EXPECT_EQ(Text->getPAddr(), Text->getAddr());

  EXPECT_EQ(countSegments(*H.Backend, llvm::ELF::PT_LOAD), 1u);
}

TEST(CreateProgramHeaders, MemoryRegionsWithDifferentDescriptorsSplitLoads) {
  Harness H = createHarness();

  ScriptMemoryRegion *Rom =
      createMemoryRegion(*H.Mod, *H.Config, "ROM", "rx", 0x10000, 0x2000);
  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x20000, 0x2000);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x40,
      /*Align=*/16);
  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x40,
      /*Align=*/16);

  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x10000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x20000);
  assignRegion(*Text, *Rom, "ROM");
  assignRegion(*Data, *Ram, "RAM");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Text->getAddr(), 0x10000u);
  EXPECT_EQ(Data->getAddr(), 0x20000u);

  ELFSegment *TextSeg = nullptr;
  ELFSegment *DataSeg = nullptr;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() != llvm::ELF::PT_LOAD)
      continue;
    if (segmentContains(*Seg, ".text"))
      TextSeg = Seg;
    if (segmentContains(*Seg, ".data"))
      DataSeg = Seg;
  }
  ASSERT_NE(TextSeg, nullptr);
  ASSERT_NE(DataSeg, nullptr);
  EXPECT_NE(TextSeg, DataSeg);
}

TEST(CreateProgramHeaders, MemoryRegionWithDistinctLMAControlsPhysicalAddr) {
  Harness H = createHarness();

  ScriptMemoryRegion *Flash =
      createMemoryRegion(*H.Mod, *H.Config, "FLASH", "rx", 0x4000, 0x1000);
  ScriptMemoryRegion *Sram =
      createMemoryRegion(*H.Mod, *H.Config, "SRAM", "rw", 0x8000, 0x1000);

  ELFSection *InitData =
      addOutputSection(*H.Mod, ".initdata", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *InitData, 0x4000);
  assignRegion(*InitData, *Flash, "FLASH");
  assignLMARegion(*InitData, *Sram, "SRAM");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(InitData->getAddr(), 0x4000u);
  EXPECT_EQ(InitData->getPAddr(), 0x8000u);
  EXPECT_NE(InitData->getAddr(), InitData->getPAddr());
}

TEST(CreateProgramHeaders, MemoryRegionSequentialPlacementRespectsAlignment) {
  Harness H = createHarness();

  ScriptMemoryRegion *Rom =
      createMemoryRegion(*H.Mod, *H.Config, "ROM", "rx", 0x12000, 0x2000);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x30,
      /*Align=*/0x20);
  ELFSection *Rodata =
      addOutputSection(*H.Mod, ".rodata", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC, /*Size=*/0x18,
                       /*Align=*/0x40);

  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x12000);
  assignRegion(*Text, *Rom, "ROM");
  assignRegion(*Rodata, *Rom, "ROM");

  EXPECT_TRUE(H.Backend->relax());

  uint64_t ExpectedRodata =
      alignTo(Text->getAddr() + Text->getSize(), Rodata->getAddrAlign());
  EXPECT_EQ(Text->getAddr(), 0x12000u);
  EXPECT_EQ(Rodata->getAddr(), ExpectedRodata);
  EXPECT_EQ(Text->getPAddr(), Text->getAddr());
  EXPECT_EQ(Rodata->getPAddr(), Rodata->getAddr());

  auto *TextSeg =
      H.Backend->getLoadSegmentForOutputSection(Text->getOutputSection());
  auto *RodataSeg =
      H.Backend->getLoadSegmentForOutputSection(Rodata->getOutputSection());
  EXPECT_EQ(TextSeg, RodataSeg);
}

TEST(CreateProgramHeaders, MemoryRegionExplicitLMAExpressionOverridesRegion) {
  Harness H = createHarness();

  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x3000, 0x4000);

  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x40,
      /*Align=*/0x20);

  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x3000);
  assignRegion(*Data, *Ram, "RAM");
  setOutputSectionLMA(*H.Mod, *H.Config, *Data, 0xA000);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Data->getAddr(), 0x3000u);
  EXPECT_EQ(Data->getPAddr(), 0xA000u);
}

TEST(CreateProgramHeaders, MemoryRegionPermissionChangeSplitsLoadSegments) {
  Harness H = createHarness();

  H.Config->getOptions().setROSegment(true);
  H.Config->getOptions().setAlignSegments(false);

  ScriptMemoryRegion *Mem =
      createMemoryRegion(*H.Mod, *H.Config, "MEM", "rwx", 0x10000, 0x10000);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x40,
      /*Align=*/0x10);
  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x20,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x10000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x11000);
  assignRegion(*Text, *Mem, "MEM");
  assignRegion(*Data, *Mem, "MEM");

  EXPECT_TRUE(H.Backend->relax());

  auto *TextSeg =
      H.Backend->getLoadSegmentForOutputSection(Text->getOutputSection());
  auto *DataSeg =
      H.Backend->getLoadSegmentForOutputSection(Data->getOutputSection());
  ASSERT_NE(TextSeg, nullptr);
  ASSERT_NE(DataSeg, nullptr);
  EXPECT_NE(TextSeg, DataSeg);

  EXPECT_NE(TextSeg->getFlag() & llvm::ELF::PF_X, 0u);
  EXPECT_EQ(DataSeg->getFlag() & llvm::ELF::PF_X, 0u);
  EXPECT_NE(DataSeg->getFlag() & llvm::ELF::PF_W, 0u);
}

TEST(CreateProgramHeaders, MemoryRegionDifferentLMARegionsSplitLoadSegments) {
  Harness H = createHarness();

  H.Config->getOptions().setAlignSegments(false);

  ScriptMemoryRegion *Vma =
      createMemoryRegion(*H.Mod, *H.Config, "VMA", "rw", 0x20000, 0x2000);
  ScriptMemoryRegion *Lma1 =
      createMemoryRegion(*H.Mod, *H.Config, "LMA1", "rw", 0x8000, 0x2000);
  ScriptMemoryRegion *Lma2 =
      createMemoryRegion(*H.Mod, *H.Config, "LMA2", "rw", 0x9000, 0x2000);

  ELFSection *Data1 = addOutputSection(
      *H.Mod, ".data1", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x20,
      /*Align=*/1);
  ELFSection *Data2 = addOutputSection(
      *H.Mod, ".data2", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x20,
      /*Align=*/1);

  setOutputSectionVMA(*H.Mod, *H.Config, *Data1, 0x20000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data2, 0x20020);
  assignRegion(*Data1, *Vma, "VMA");
  assignRegion(*Data2, *Vma, "VMA");
  assignLMARegion(*Data1, *Lma1, "LMA1");
  assignLMARegion(*Data2, *Lma2, "LMA2");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Data1->getPAddr(), 0x8000u);
  EXPECT_EQ(Data2->getPAddr(), 0x9000u);

  auto *Seg1 =
      H.Backend->getLoadSegmentForOutputSection(Data1->getOutputSection());
  auto *Seg2 =
      H.Backend->getLoadSegmentForOutputSection(Data2->getOutputSection());
  ASSERT_NE(Seg1, nullptr);
  ASSERT_NE(Seg2, nullptr);
  EXPECT_NE(Seg1, Seg2);
}

TEST(CreateProgramHeaders, MemoryRegionSharedLMARegionUsesSequentialPhysAddrs) {
  Harness H = createHarness();

  H.Config->getOptions().setAlignSegments(false);

  ScriptMemoryRegion *Vma =
      createMemoryRegion(*H.Mod, *H.Config, "VMA", "rw", 0x30000, 0x2000);
  ScriptMemoryRegion *Flash =
      createMemoryRegion(*H.Mod, *H.Config, "FLASH", "rw", 0xA000, 0x2000);

  ELFSection *Data1 = addOutputSection(
      *H.Mod, ".data1", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x10,
      /*Align=*/1);
  ELFSection *Data2 = addOutputSection(
      *H.Mod, ".data2", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x10,
      /*Align=*/1);

  setOutputSectionVMA(*H.Mod, *H.Config, *Data1, 0x30000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data2, 0x30010);
  assignRegion(*Data1, *Vma, "VMA");
  assignRegion(*Data2, *Vma, "VMA");
  assignLMARegion(*Data1, *Flash, "FLASH");
  assignLMARegion(*Data2, *Flash, "FLASH");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Data1->getPAddr(), 0xA000u);
  EXPECT_EQ(Data2->getPAddr(), 0xA010u);
  EXPECT_NE(Data1->getPAddr(), Data1->getAddr());
  EXPECT_NE(Data2->getPAddr(), Data2->getAddr());
}

TEST(CreateProgramHeaders, MemoryRegionMixProgBitsAndBssStillSplitsAfterBss) {
  Harness H = createHarness();

  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x20000, 0x2000);

  ELFSection *Data1 = addOutputSection(
      *H.Mod, ".data1", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x10,
      /*Align=*/0x10);
  ELFSection *Bss1 =
      addOutputSection(*H.Mod, ".bss1", llvm::ELF::SHT_NOBITS,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/0x10, /*Align=*/0x10);
  ELFSection *Data2 = addOutputSection(
      *H.Mod, ".data2", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x10,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Data1, 0x20000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Bss1, 0x20010);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data2, 0x20020);
  assignRegion(*Data1, *Ram, "RAM");
  assignRegion(*Bss1, *Ram, "RAM");
  assignRegion(*Data2, *Ram, "RAM");

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *Load0 = nullptr;
  ELFSegment *Load1 = nullptr;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() != llvm::ELF::PT_LOAD)
      continue;
    if (!Load0)
      Load0 = Seg;
    else if (!Load1)
      Load1 = Seg;
  }
  ASSERT_NE(Load0, nullptr);
  ASSERT_NE(Load1, nullptr);

  EXPECT_TRUE(segmentContains(*Load0, ".data1"));
  EXPECT_TRUE(segmentContains(*Load0, ".bss1"));
  EXPECT_TRUE(segmentContains(*Load1, ".data2"));
}

TEST(CreateProgramHeaders, MemoryRegionOnlyBssProducesAtMostOneLoadSegment) {
  Harness H = createHarness();

  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x30000, 0x2000);

  ELFSection *Bss1 =
      addOutputSection(*H.Mod, ".bss1", llvm::ELF::SHT_NOBITS,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/0x20, /*Align=*/0x10);
  ELFSection *Bss2 =
      addOutputSection(*H.Mod, ".bss2", llvm::ELF::SHT_NOBITS,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Bss1, 0x30000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Bss2, 0x30040);
  assignRegion(*Bss1, *Ram, "RAM");
  assignRegion(*Bss2, *Ram, "RAM");

  EXPECT_TRUE(H.Backend->relax());

  std::vector<ELFSegment *> Loads;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments())
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      Loads.push_back(Seg);

  ASSERT_LE(Loads.size(), 1u);
  if (!Loads.empty()) {
    EXPECT_TRUE(segmentContains(*Loads[0], ".bss1"));
    EXPECT_TRUE(segmentContains(*Loads[0], ".bss2"));
  }
}

TEST(CreateProgramHeaders, MemoryRegionNonAllocInMiddleNotInLoadSegment) {
  Harness H = createHarness();

  ScriptMemoryRegion *Rom =
      createMemoryRegion(*H.Mod, *H.Config, "ROM", "rx", 0x40000, 0x2000);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x40,
      /*Align=*/0x10);
  ELFSection *Debug =
      addOutputSection(*H.Mod, ".debug", llvm::ELF::SHT_PROGBITS,
                       /*Flags=*/0, /*Size=*/0x10,
                       /*Align=*/1);
  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x20,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x40000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x41000);
  assignRegion(*Text, *Rom, "ROM");
  assignRegion(*Data, *Rom, "ROM");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Debug->getAddr(), 0u);
  EXPECT_EQ(Debug->getPAddr(), 0u);
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      EXPECT_FALSE(segmentContains(*Seg, ".debug"));
  }

  EXPECT_EQ(Text->getAddr(), 0x40000u);
  EXPECT_EQ(Data->getAddr(), 0x41000u);
}

TEST(CreateProgramHeaders, MemoryRegionDiscardSectionNotInLoadSegment) {
  Harness H = createHarness();

  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x50000, 0x2000);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x20,
      /*Align=*/0x10);
  ELFSection *Discard =
      addOutputSection(*H.Mod, "/DISCARD/", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC, /*Size=*/0x10, /*Align=*/1);
  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x20,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x50000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x50100);
  assignRegion(*Text, *Ram, "RAM");
  assignRegion(*Data, *Ram, "RAM");
  assignRegion(*Discard, *Ram, "RAM");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Discard->getAddr(), 0u);
  EXPECT_EQ(Discard->getPAddr(), 0u);
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      EXPECT_FALSE(segmentContains(*Seg, "/DISCARD/"));
  }
}

TEST(CreateProgramHeaders,
     MemoryRegionEmptySectionWithLmaRegionDoesNotShiftPhysAddrs) {
  Harness H = createHarness();

  ScriptMemoryRegion *Vma =
      createMemoryRegion(*H.Mod, *H.Config, "ROM", "rx", 0x60000, 0x2000);
  ScriptMemoryRegion *Lma =
      createMemoryRegion(*H.Mod, *H.Config, "FLASH", "rx", 0x1000, 0x2000);

  ELFSection *Empty = addOutputSection(
      *H.Mod, ".empty", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0,
      /*Align=*/0x10);
  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x20,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Empty, 0x60000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x61000);
  assignRegion(*Empty, *Vma, "ROM");
  assignRegion(*Text, *Vma, "ROM");
  assignLMARegion(*Empty, *Lma, "FLASH");
  assignLMARegion(*Text, *Lma, "FLASH");

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Empty->getAddr(), 0x60000u);
  EXPECT_EQ(Empty->getPAddr(), 0x1000u);

  EXPECT_EQ(Text->getAddr(), 0x61000u);
  EXPECT_EQ(Text->getPAddr(), 0x1000u);
}

TEST(CreateProgramHeaders, MemoryRegionWithInterpLoadsProgramHeaders) {
  Harness H = createHarness();

  ScriptMemoryRegion *Rom =
      createMemoryRegion(*H.Mod, *H.Config, "ROM", "rx", 0x10000, 0x2000);

  ELFSection *Interp = addOutputSection(
      *H.Mod, ".interp", llvm::ELF::SHT_PROGBITS, llvm::ELF::SHF_ALLOC,
      /*Size=*/8, /*Align=*/1);
  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x20,
      /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Interp, 0x10000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Text, 0x10100);
  assignRegion(*Interp, *Rom, "ROM");
  assignRegion(*Text, *Rom, "ROM");

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *PhdrSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_PHDR);
  ASSERT_NE(PhdrSeg, nullptr);
  EXPECT_TRUE(segmentContains(*PhdrSeg, "__pHdr__"));

  ELFSegment *InterpSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_INTERP);
  ASSERT_NE(InterpSeg, nullptr);
  EXPECT_TRUE(segmentContains(*InterpSeg, ".interp"));

  auto *LoadInterp =
      H.Backend->getLoadSegmentForOutputSection(Interp->getOutputSection());
  ASSERT_NE(LoadInterp, nullptr);
  EXPECT_TRUE(segmentContains(*LoadInterp, ".interp"));
}

TEST(CreateProgramHeaders, RoSegmentSplitsRXAndRIntoSeparateLoadSegments) {
  Harness H = createHarness();

  H.Config->getOptions().setROSegment(true);
  H.Config->getOptions().setAlignSegments(false);

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/0x200, /*Align=*/16);
  addOutputSection(*H.Mod, ".rodata", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/0x44, /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *TextSeg = nullptr;
  ELFSegment *RodataSeg = nullptr;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() != llvm::ELF::PT_LOAD)
      continue;
    if (segmentContains(*Seg, ".text"))
      TextSeg = Seg;
    if (segmentContains(*Seg, ".rodata"))
      RodataSeg = Seg;
  }

  ASSERT_NE(TextSeg, nullptr);
  ASSERT_NE(RodataSeg, nullptr);
  EXPECT_NE(TextSeg, RodataSeg);
}

TEST(CreateProgramHeaders, NoRoSegmentMergesRODataIntoTextLoadSegment) {
  Harness H = createHarness();

  H.Config->getOptions().setROSegment(false);
  H.Config->getOptions().setAlignSegments(false);

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/0x200, /*Align=*/16);
  addOutputSection(*H.Mod, ".rodata", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC, /*Size=*/0x44, /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *LoadSeg = nullptr;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() != llvm::ELF::PT_LOAD)
      continue;
    if (segmentContains(*Seg, ".text") && segmentContains(*Seg, ".rodata")) {
      LoadSeg = Seg;
      break;
    }
  }

  ASSERT_NE(LoadSeg, nullptr);
}

TEST(CreateProgramHeaders,
     SeparateCodePageAlignsBoundaryWhenAlignSegmentsDisabled) {
  Harness H = createHarness();

  H.Config->getOptions().setROSegment(true);
  H.Config->getOptions().setAlignSegments(false);
  EXPECT_TRUE(
      H.Config->getOptions().addZOption(ZOption(ZOption::SeparateCode, 0)));

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x200,
      /*Align=*/16);
  ELFSection *Rodata =
      addOutputSection(*H.Mod, ".rodata", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC, /*Size=*/0x44,
                       /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  uint64_t Expected =
      alignTo(Text->getAddr() + Text->getSize(), H.Backend->getABIPageSize());
  EXPECT_EQ(Rodata->getAddr(), Expected);
  EXPECT_EQ(Rodata->getAddr() % H.Backend->getABIPageSize(), 0u);
}

TEST(CreateProgramHeaders,
     NoSeparateCodeAvoidsPageAlignWhenAlignSegmentsDisabled) {
  Harness H = createHarness();

  H.Config->getOptions().setROSegment(true);
  H.Config->getOptions().setAlignSegments(false);
  EXPECT_TRUE(
      H.Config->getOptions().addZOption(ZOption(ZOption::NoSeparateCode, 0)));

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x200,
      /*Align=*/16);
  ELFSection *Rodata =
      addOutputSection(*H.Mod, ".rodata", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC, /*Size=*/0x44,
                       /*Align=*/4);

  EXPECT_TRUE(H.Backend->relax());

  uint64_t Expected =
      alignTo(Text->getAddr() + Text->getSize(), Rodata->getAddrAlign());
  EXPECT_EQ(Rodata->getAddr(), Expected);
  EXPECT_NE(Rodata->getAddr() % H.Backend->getABIPageSize(), 0u);
}

TEST(CreateProgramHeaders, OnlyTdataCreatesPTTLS) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE |
                       llvm::ELF::SHF_TLS,
                   /*Size=*/8, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TLSSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TLSSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tdata"));
  EXPECT_FALSE(segmentContains(*TLSSeg, ".tbss"));
}

TEST(CreateProgramHeaders, OnlyTbssCreatesPTTLS) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE |
                       llvm::ELF::SHF_TLS,
                   /*Size=*/8, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TLSSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TLSSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tbss"));
  EXPECT_FALSE(segmentContains(*TLSSeg, ".tdata"));
}

TEST(CreateProgramHeaders, EmptyTbssDoesNotIncreasePTTLSMemorySize) {
  Harness H = createHarness();

  ELFSection *Tdata = addOutputSection(
      *H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/4, /*Align=*/4);
  ELFSection *Tbss = addOutputSection(
      *H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0, /*Align=*/4);
  Tbss->setWantedInOutput(true);

  setOutputSectionVMA(*H.Mod, *H.Config, *Tdata, 0x10000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Tbss, 0x20000);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TLSSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TLSSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tbss"));
  EXPECT_EQ(TLSSeg->getMemsz(), 4u);
}

TEST(CreateProgramHeaders, EmptyLeadingTbssDoesNotMoveTLSStart) {
  Harness H = createHarness();

  ELFSection *Tbss = addOutputSection(
      *H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0, /*Align=*/4);
  Tbss->setWantedInOutput(true);
  ELFSection *Tdata = addOutputSection(
      *H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/4, /*Align=*/4);

  setOutputSectionVMA(*H.Mod, *H.Config, *Tbss, 0x10000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Tdata, 0x20000);

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TLSSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TLSSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TLSSeg, ".tbss"));
  EXPECT_EQ(TLSSeg->getVaddr(), 0x20000u);
  EXPECT_EQ(TLSSeg->getMemsz(), 4u);
}

TEST(CreateProgramHeaders, NonAllocSectionInMiddleNotInLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/0x20, /*Align=*/16);
  ELFSection *Debug =
      addOutputSection(*H.Mod, ".debug", llvm::ELF::SHT_PROGBITS,
                       /*Flags=*/0, /*Size=*/0x10,
                       /*Align=*/1);
  addOutputSection(*H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/0x20, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Debug->getAddr(), 0u);
  EXPECT_EQ(Debug->getPAddr(), 0u);

  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      EXPECT_FALSE(segmentContains(*Seg, ".debug"));
  }
}

TEST(CreateProgramHeaders, DiscardSectionIsNotPlacedInLoadSegment) {
  Harness H = createHarness();

  addOutputSection(*H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
                   /*Size=*/0x20, /*Align=*/16);
  ELFSection *Discard =
      addOutputSection(*H.Mod, "/DISCARD/", llvm::ELF::SHT_PROGBITS,
                       llvm::ELF::SHF_ALLOC, /*Size=*/0x10, /*Align=*/1);
  addOutputSection(*H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
                   llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                   /*Size=*/0x20, /*Align=*/8);

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Discard->getAddr(), 0u);
  EXPECT_EQ(Discard->getPAddr(), 0u);

  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getType() == llvm::ELF::PT_LOAD)
      EXPECT_FALSE(segmentContains(*Seg, "/DISCARD/"));
  }
}

TEST(CreateProgramHeaders, PhdrsSpecifiedUsesScriptSegments) {
  Harness H = createHarness();

  H.Mod->getScript().setPhdrsSpecified();

  PhdrSpec LoadSpec;
  LoadSpec.Name = make<StrToken>("LOAD");
  LoadSpec.ThisType = llvm::ELF::PT_LOAD;
  LoadSpec.ScriptHasFileHdr = true;
  LoadSpec.ScriptHasPhdr = true;
  H.Mod->getScript().insertPhdrSpec(LoadSpec);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/16,
      /*Align=*/16);

  auto *OS = Text->getOutputSection();
  ASSERT_NE(OS, nullptr);
  auto *PhdrsList = make<StringList>();
  PhdrsList->pushBack(make<StrToken>("LOAD"));
  OS->getEpilog().ScriptPhdrs = PhdrsList;

  EXPECT_FALSE(H.Backend->createSegmentsFromLinkerScript());
  EXPECT_TRUE(H.Backend->relax());
  EXPECT_GE(countSegments(*H.Backend, llvm::ELF::PT_LOAD), 1u);

  ASSERT_NE(H.Backend->getEhdr(), nullptr);
  ASSERT_NE(H.Backend->getPhdr(), nullptr);
  EXPECT_NE(H.Backend->getEhdr()->getOutputSection(), nullptr);
  EXPECT_NE(H.Backend->getPhdr()->getOutputSection(), nullptr);
}

TEST(CreateProgramHeaders, PhdrsCommandCreatesSegmentsFromScript) {
  Harness H = createHarness();

  LinkerScript &Script = H.Mod->getScript();
  Script.setPhdrsSpecified();

  auto makeSpec = [&](llvm::StringRef Name, uint32_t Type) {
    PhdrSpec Spec;
    Spec.Name = make<StrToken>(Name.str());
    Spec.ThisType = Type;
    Script.insertPhdrSpec(Spec);
  };

  makeSpec("PH_TEXT", llvm::ELF::PT_LOAD);
  makeSpec("PH_TLS", llvm::ELF::PT_TLS);
  makeSpec("PH_STACK", llvm::ELF::PT_GNU_STACK);

  ELFSection *Text = addOutputSection(
      *H.Mod, ".text", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, /*Size=*/0x20,
      /*Align=*/16);
  ELFSection *Tdata = addOutputSection(
      *H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0x10, /*Align=*/8);

  auto attachPhdr = [&](ELFSection *Sec, llvm::StringRef Name) {
    auto *List = make<StringList>();
    List->pushBack(make<StrToken>(Name.str()));
    Sec->getOutputSection()->getEpilog().ScriptPhdrs = List;
  };
  attachPhdr(Text, "PH_TEXT");
  attachPhdr(Tdata, "PH_TLS");

  EXPECT_FALSE(H.Backend->createSegmentsFromLinkerScript());
  EXPECT_TRUE(H.Backend->relax());

  ELFSegment *TextSeg = nullptr;
  ELFSegment *TlsSeg = nullptr;
  for (auto *Seg : H.Backend->getELFSegmentTable().getSegments()) {
    if (Seg->getName() == "PH_TEXT")
      TextSeg = Seg;
    if (Seg->getName() == "PH_TLS")
      TlsSeg = Seg;
  }

  ASSERT_NE(TextSeg, nullptr);
  ASSERT_NE(TlsSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TextSeg, ".text"));
  EXPECT_TRUE(segmentContains(*TlsSeg, ".tdata"));
}

TEST(CreateProgramHeaders, TlsSectionsRespectMemoryRegions) {
  Harness H = createHarness();

  ScriptMemoryRegion *Tls =
      createMemoryRegion(*H.Mod, *H.Config, "TLSRAM", "rw", 0x7000, 0x1000);

  ELFSection *Tdata = addOutputSection(
      *H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0x20, /*Align=*/0x10);
  ELFSection *Tbss = addOutputSection(
      *H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Tdata, 0x7000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Tbss, 0x7020);
  assignRegion(*Tdata, *Tls, "TLSRAM");
  assignRegion(*Tbss, *Tls, "TLSRAM");

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TlsSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TlsSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TlsSeg, ".tdata"));
  EXPECT_TRUE(segmentContains(*TlsSeg, ".tbss"));

  EXPECT_EQ(Tdata->getAddr(), 0x7000u);
  EXPECT_EQ(Tbss->getAddr(), 0x7020u);
  EXPECT_EQ(Tdata->getPAddr(), Tdata->getAddr());
  EXPECT_EQ(Tbss->getPAddr(), Tbss->getAddr());

  auto *LoadTdata =
      H.Backend->getLoadSegmentForOutputSection(Tdata->getOutputSection());
  auto *LoadTbss =
      H.Backend->getLoadSegmentForOutputSection(Tbss->getOutputSection());
  EXPECT_EQ(LoadTdata, LoadTbss);
}

TEST(CreateProgramHeaders, OnlyTdataInMemoryRegionCreatesPTTLS) {
  Harness H = createHarness();

  ScriptMemoryRegion *Tls =
      createMemoryRegion(*H.Mod, *H.Config, "TLSRAM", "rw", 0x9000, 0x1000);

  ELFSection *Tdata = addOutputSection(
      *H.Mod, ".tdata", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Tdata, 0x9000);
  assignRegion(*Tdata, *Tls, "TLSRAM");

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TlsSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TlsSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TlsSeg, ".tdata"));
  EXPECT_FALSE(segmentContains(*TlsSeg, ".tbss"));
}

TEST(CreateProgramHeaders, OnlyTbssInMemoryRegionCreatesPTTLS) {
  Harness H = createHarness();

  ScriptMemoryRegion *Tls =
      createMemoryRegion(*H.Mod, *H.Config, "TLSRAM", "rw", 0xA000, 0x1000);

  ELFSection *Tbss = addOutputSection(
      *H.Mod, ".tbss", llvm::ELF::SHT_NOBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_TLS,
      /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Tbss, 0xA000);
  assignRegion(*Tbss, *Tls, "TLSRAM");

  EXPECT_TRUE(H.Backend->relax());

  const ELFSegment *TlsSeg =
      H.Backend->getELFSegmentTable().find(llvm::ELF::PT_TLS);
  ASSERT_NE(TlsSeg, nullptr);
  EXPECT_TRUE(segmentContains(*TlsSeg, ".tbss"));
  EXPECT_FALSE(segmentContains(*TlsSeg, ".tdata"));
}

TEST(CreateProgramHeaders, AlignWithInputKeepsPhysicalDelta) {
  Harness H = createHarness();

  ScriptMemoryRegion *Ram =
      createMemoryRegion(*H.Mod, *H.Config, "RAM", "rw", 0x8000, 0x2000);

  ELFSection *Data = addOutputSection(
      *H.Mod, ".data", llvm::ELF::SHT_PROGBITS,
      llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, /*Size=*/0x30,
      /*Align=*/0x10);
  ELFSection *Bss =
      addOutputSection(*H.Mod, ".bss", llvm::ELF::SHT_NOBITS,
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
                       /*Size=*/0x20, /*Align=*/0x10);

  setOutputSectionVMA(*H.Mod, *H.Config, *Data, 0x8000);
  setOutputSectionVMA(*H.Mod, *H.Config, *Bss, 0x8040);
  assignRegion(*Data, *Ram, "RAM");
  assignRegion(*Bss, *Ram, "RAM");
  Bss->getOutputSection()->getProlog().setAlignWithInput();

  EXPECT_TRUE(H.Backend->relax());

  EXPECT_EQ(Data->getPAddr(), Data->getAddr());
  EXPECT_EQ(Bss->getPAddr() - Data->getPAddr(),
            Bss->getAddr() - Data->getAddr());
}

} // namespace
