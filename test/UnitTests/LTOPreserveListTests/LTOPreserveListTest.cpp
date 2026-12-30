//===- implTest.cpp -------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Support/FileSystem.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/SymbolResolver/StaticResolver.h"
#include <LTOPreserveListTest.h>

using namespace eld;

//===----------------------------------------------------------------------===//
// LTOPreserveListTest
//===----------------------------------------------------------------------===//
// Constructor can do set-up work for all test here.
LTOPreserveListTest::LTOPreserveListTest() {
  // create testee. modify it if need

  DiagEngine = make<DiagnosticEngine>(/*useColor=*/false);
  Resolver = make<StaticResolver>();
  Config = make<LinkerConfig>(DiagEngine, "hexagon-unknown-elf");
  LinkerScript Script(*Config);
}

// Destructor can do clean-up work that doesn't throw exceptions here.
LTOPreserveListTest::~LTOPreserveListTest() {}

// SetUp() will be called immediately before each test.
void LTOPreserveListTest::SetUp() {}

// TearDown() will be called immediately after each test.
void LTOPreserveListTest::TearDown() {}

//==========================================================================//
// Testcases
//
TEST_F(LTOPreserveListTest, SimplePreserve) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");

  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  OldSym->setDesc(ResolveInfo::Define);
  OldSym->setInBitCode(true);

  NewSym->setDesc(ResolveInfo::Undefined);
  NewSym->setInBitCode(false);

  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(OldSym->shouldPreserve());
}

TEST_F(LTOPreserveListTest, PreserveCommon) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");

  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  OldSym->setDesc(ResolveInfo::Common);
  OldSym->setInBitCode(true);

  NewSym->setDesc(ResolveInfo::Common);
  NewSym->setInBitCode(false);

  ASSERT_TRUE(eld::ResolveInfo::Common == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Common == OldSym->getDesc());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(OldSym->shouldPreserve());
}

TEST_F(LTOPreserveListTest, PreserveWeak) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");

  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  OldSym->setDesc(ResolveInfo::Define);
  OldSym->setBinding(ResolveInfo::Weak);
  OldSym->setInBitCode(true);

  NewSym->setDesc(ResolveInfo::Undefined);
  NewSym->setInBitCode(false);

  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Weak == OldSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(OldSym->shouldPreserve());
}

TEST_F(LTOPreserveListTest, PreserveWithPartition) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");

  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  OldSym->setDesc(ResolveInfo::Define);
  OldSym->setBinding(ResolveInfo::Global);
  OldSym->setInBitCode(true);

  NewSym->setDesc(ResolveInfo::Undefined);
  NewSym->setInBitCode(false);

  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(OldSym->shouldPreserve());

  // After LTO, the make<symbols> should override the symbols from bitcode.
  ResolveInfo *NewSymAfterLtoUndef = make<ResolveInfo>("abc");
  Input *In3 = make<Input>("lto1.o", DiagEngine);
  In3->setResolvedPath("lto1.o");
  NewSymAfterLtoUndef->setResolvedOrigin(make<InputFile>(In3, DiagEngine));
  NewSymAfterLtoUndef->setDesc(ResolveInfo::Undefined);
  NewSymAfterLtoUndef->setInBitCode(false);

  ResolveInfo *NewSymAfterLtoDef = make<ResolveInfo>("abc");
  Input *In4 = make<Input>("lto2.o", DiagEngine);
  In4->setResolvedPath("lto2.o");
  NewSymAfterLtoDef->setResolvedOrigin(make<InputFile>(In4, DiagEngine));
  NewSymAfterLtoDef->setDesc(ResolveInfo::Define);
  NewSymAfterLtoDef->setInBitCode(false);

  Resolver->resolve(*OldSym, *NewSymAfterLtoUndef, Override, 0x0, Config, true);
  ASSERT_TRUE(OldSym->isBitCode());
}

TEST_F(LTOPreserveListTest, PreserveCommonRef) {
  // Symbol D in a.c as a Defined symbol.
  ResolveInfo *OldSym = make<ResolveInfo>("D");
  // Symbol D in b.c as a common symbol.
  ResolveInfo *NewSym = make<ResolveInfo>("D");

  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  OldSym->setDesc(ResolveInfo::Define);
  OldSym->setInBitCode(true);

  NewSym->setDesc(ResolveInfo::Common);
  NewSym->setInBitCode(false);

  ASSERT_FALSE(eld::ResolveInfo::Common == OldSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Common == NewSym->getDesc());
  bool Override = true;
  Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(OldSym->shouldPreserve());
}
