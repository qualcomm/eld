//===- implTest.cpp -------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//
#include "eld/SymbolResolver/StaticResolver.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Support/FileSystem.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include <StaticResolverTest.h>

using namespace eld;

//===----------------------------------------------------------------------===//
// StaticResolverTest
//===----------------------------------------------------------------------===//
// Constructor can do set-up work for all test here.
StaticResolverTest::StaticResolverTest() {
  // create testee. modify it if need
  Resolver = make<StaticResolver>();

  DiagEngine = make<DiagnosticEngine>(/*useColor=*/false);
  Config = make<LinkerConfig>(DiagEngine, "hexagon-unknown-elf");
  LinkerScript Script(*Config);
}

// Destructor can do clean-up work that doesn't throw exceptions here.
StaticResolverTest::~StaticResolverTest() {}

// SetUp() will be called immediately before each test.
void StaticResolverTest::SetUp() {}

// TearDown() will be called immediately after each test.
void StaticResolverTest::TearDown() {}

//==========================================================================//
// Testcases
//
TEST_F(StaticResolverTest, MDEF) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.o", DiagEngine);
  In1->setResolvedPath("a.o");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.so", DiagEngine);
  In2->setResolvedPath("b.so");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setDesc(ResolveInfo::Define);
  OldSym->setDesc(ResolveInfo::Define);
  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::DefineFlag == NewSym->getSymbolInfoBits());
  ASSERT_TRUE(eld::ResolveInfo::DefineFlag == OldSym->getSymbolInfoBits());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
}

TEST_F(StaticResolverTest, MDEFD) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.o", DiagEngine);
  In1->setResolvedPath("a.o");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  OldSym->setDesc(ResolveInfo::Undefined);

  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In2 = make<Input>("b.so", DiagEngine);
  In2->setResolvedPath("b.so");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setDesc(ResolveInfo::Define);
  NewSym->setSource(true);

  ASSERT_TRUE(eld::ResolveInfo::Undefined == OldSym->getDesc());
  ASSERT_TRUE(OldSym->isUndef());

  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(NewSym->isDefine());
  ASSERT_TRUE(NewSym->isDyn());

  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(OldSym->isDyn());
  ASSERT_TRUE(OldSym->isDefine());
  ASSERT_TRUE(Override);
}

TEST_F(StaticResolverTest, DUND) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo::Visibility oldV = ResolveInfo::Protected;
  Input *In1 = make<Input>("a.so", DiagEngine);
  In1->setResolvedPath("a.so");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  OldSym->setDesc(ResolveInfo::Define);
  OldSym->setSource(true);
  OldSym->setVisibility(oldV);

  ResolveInfo::Visibility newV = ResolveInfo::Default;
  ResolveInfo *NewSym = make<ResolveInfo>("abc");

  Input *In2 = make<Input>("b.o", DiagEngine);
  In2->setResolvedPath("b.o");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  NewSym->setDesc(ResolveInfo::Undefined);
  NewSym->setVisibility(newV);

  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  ASSERT_TRUE(OldSym->isDefine());
  ASSERT_TRUE(OldSym->isDyn());

  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  ASSERT_TRUE(NewSym->isUndef());

  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(OldSym->getVisibility() == newV);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
}

TEST_F(StaticResolverTest, VisibilityProtected) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.o", DiagEngine);
  In1->setResolvedPath("a.o");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  OldSym->setDesc(ResolveInfo::Undefined);
  OldSym->setVisibility(ResolveInfo::Protected);

  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In2 = make<Input>("b.so", DiagEngine);
  In2->setResolvedPath("b.so");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  NewSym->setDesc(ResolveInfo::Define);
  NewSym->setSource(true);

  ASSERT_TRUE(eld::ResolveInfo::Undefined == OldSym->getDesc());
  ASSERT_TRUE(OldSym->isUndef());
  ASSERT_TRUE(OldSym->getVisibility() == ResolveInfo::Protected);

  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(NewSym->isDefine());
  ASSERT_TRUE(NewSym->isDyn());

  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(OldSym->isUndef());
  ASSERT_FALSE(Override);
}

TEST_F(StaticResolverTest, VisibilityHidden) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.o", DiagEngine);
  In1->setResolvedPath("a.o");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  OldSym->setDesc(ResolveInfo::Undefined);
  OldSym->setVisibility(ResolveInfo::Hidden);

  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In2 = make<Input>("b.so", DiagEngine);
  In2->setResolvedPath("b.so");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setDesc(ResolveInfo::Define);
  NewSym->setSource(true);

  ASSERT_TRUE(eld::ResolveInfo::Undefined == OldSym->getDesc());
  ASSERT_TRUE(OldSym->isUndef());
  ASSERT_TRUE(OldSym->getVisibility() == ResolveInfo::Hidden);

  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(NewSym->isDefine());
  ASSERT_TRUE(NewSym->isDyn());

  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(OldSym->isUndef());
  ASSERT_FALSE(Override);
}

TEST_F(StaticResolverTest, DynDefAfterDynUndef) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  NewSym->setBinding(ResolveInfo::Global);
  OldSym->setBinding(ResolveInfo::Global);
  NewSym->setDesc(ResolveInfo::Undefined);
  OldSym->setDesc(ResolveInfo::Define);
  NewSym->setSource(true);
  OldSym->setSource(true);

  NewSym->setSize(0);

  OldSym->setSize(1);

  ASSERT_TRUE(eld::ResolveInfo::Global == NewSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Global == OldSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(1 == OldSym->getSize());
}

TEST_F(StaticResolverTest, DynDefAfterDynDef) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  NewSym->setBinding(ResolveInfo::Global);
  OldSym->setBinding(ResolveInfo::Global);
  NewSym->setDesc(ResolveInfo::Define);
  OldSym->setDesc(ResolveInfo::Define);
  NewSym->setSource(true);
  OldSym->setSource(true);

  NewSym->setSize(0);

  OldSym->setSize(1);

  ASSERT_TRUE(eld::ResolveInfo::Global == NewSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Global == OldSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(1 == OldSym->getSize());
}

TEST_F(StaticResolverTest, DynUndefAfterDynUndef) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));

  NewSym->setBinding(ResolveInfo::Global);
  OldSym->setBinding(ResolveInfo::Global);
  NewSym->setDesc(ResolveInfo::Undefined);
  OldSym->setDesc(ResolveInfo::Undefined);
  NewSym->setSource(true);
  OldSym->setSource(true);

  NewSym->setSize(0);

  OldSym->setSize(1);

  ASSERT_TRUE(eld::ResolveInfo::Global == NewSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Global == OldSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Undefined == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Undefined == OldSym->getDesc());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(1 == OldSym->getSize());
}

TEST_F(StaticResolverTest, OverrideWeakByGlobal) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setBinding(ResolveInfo::Global);
  OldSym->setBinding(ResolveInfo::Weak);
  NewSym->setSize(0);
  OldSym->setSize(1);

  ASSERT_TRUE(eld::ResolveInfo::Global == NewSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Weak == OldSym->getBinding());

  ASSERT_TRUE(eld::ResolveInfo::GlobalFlag == NewSym->getSymbolInfoBits());
  ASSERT_TRUE(eld::ResolveInfo::WeakFlag == OldSym->getSymbolInfoBits());
  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(Override);
  ASSERT_TRUE(0 == OldSym->getSize());
}

TEST_F(StaticResolverTest, DynWeakAfterDynDef) {

  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  OldSym->setBinding(ResolveInfo::Weak);
  NewSym->setBinding(ResolveInfo::Global);

  NewSym->setSource(true);
  OldSym->setSource(true);

  OldSym->setDesc(ResolveInfo::Define);
  NewSym->setDesc(ResolveInfo::Define);

  NewSym->setSize(0);

  OldSym->setSize(1);

  ASSERT_TRUE(eld::ResolveInfo::Weak == OldSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Global == NewSym->getBinding());
  ASSERT_TRUE(eld::ResolveInfo::Define == OldSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Define == NewSym->getDesc());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_FALSE(Override);
  ASSERT_TRUE(1 == OldSym->getSize());
}

TEST_F(StaticResolverTest, MarkByBiggerCommon) {

  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setDesc(ResolveInfo::Common);
  OldSym->setDesc(ResolveInfo::Common);
  NewSym->setSize(999);
  OldSym->setSize(0);

  ASSERT_TRUE(eld::ResolveInfo::Common == NewSym->getDesc());
  ASSERT_TRUE(eld::ResolveInfo::Common == OldSym->getDesc());

  ASSERT_TRUE(eld::ResolveInfo::CommonFlag == NewSym->getSymbolInfoBits());
  ASSERT_TRUE(eld::ResolveInfo::CommonFlag == OldSym->getSymbolInfoBits());
  bool Override = true;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(Override);
  ASSERT_TRUE(999 == OldSym->getSize());
}

TEST_F(StaticResolverTest, OverrideByBiggerCommon) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  NewSym->setDesc(ResolveInfo::Common);
  OldSym->setDesc(ResolveInfo::Common);
  OldSym->setBinding(ResolveInfo::Weak);
  NewSym->setSize(999);
  OldSym->setSize(0);

  ASSERT_TRUE(ResolveInfo::Common == NewSym->getDesc());
  ASSERT_TRUE(ResolveInfo::Common == OldSym->getDesc());
  ASSERT_TRUE(ResolveInfo::Weak == OldSym->getBinding());

  ASSERT_TRUE(ResolveInfo::CommonFlag == NewSym->getSymbolInfoBits());
  ASSERT_TRUE((ResolveInfo::WeakFlag | ResolveInfo::CommonFlag) ==
              OldSym->getSymbolInfoBits());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(Override);
  ASSERT_TRUE(999 == OldSym->getSize());
}

TEST_F(StaticResolverTest, OverrideCommonByDefine) {
  ResolveInfo *OldSym = make<ResolveInfo>("abc");
  ResolveInfo *NewSym = make<ResolveInfo>("abc");
  Input *In1 = make<Input>("a.c", DiagEngine);
  In1->setResolvedPath("a.c");
  OldSym->setResolvedOrigin(make<InputFile>(In1, DiagEngine));
  Input *In2 = make<Input>("b.c", DiagEngine);
  In2->setResolvedPath("b.c");
  NewSym->setResolvedOrigin(make<InputFile>(In2, DiagEngine));
  OldSym->setDesc(ResolveInfo::Common);
  OldSym->setSize(0);

  NewSym->setDesc(ResolveInfo::Define);
  NewSym->setSize(999);

  ASSERT_TRUE(ResolveInfo::Define == NewSym->getDesc());
  ASSERT_TRUE(ResolveInfo::Common == OldSym->getDesc());

  ASSERT_TRUE(ResolveInfo::DefineFlag == NewSym->getSymbolInfoBits());
  ASSERT_TRUE(ResolveInfo::CommonFlag == OldSym->getSymbolInfoBits());

  bool Override = false;
  bool result =
      Resolver->resolve(*OldSym, *NewSym, Override, 0x0, Config, false);
  ASSERT_TRUE(result);
  ASSERT_TRUE(Override);
  ASSERT_TRUE(999 == OldSym->getSize());
}

TEST_F(StaticResolverTest, SetUpDesc) {
  ResolveInfo *Sym = make<ResolveInfo>("abc");
  Input *In = make<Input>("a.c", DiagEngine);
  In->setResolvedPath("a.c");
  Sym->setResolvedOrigin(make<InputFile>(In, DiagEngine));

  Sym->setIsSymbol(true);

  //  ASSERT_FALSE( sym->isSymbol() );
  ASSERT_TRUE(Sym->isSymbol());
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setIsSymbol(false);
  ASSERT_FALSE(Sym->isSymbol());
  //  ASSERT_TRUE( sym->isSymbol() );
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setDesc(ResolveInfo::Define);
  ASSERT_FALSE(Sym->isSymbol());
  //  ASSERT_TRUE( sym->isSymbol() );
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_TRUE(Sym->isDefine());
  ASSERT_FALSE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(ResolveInfo::Define == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setDesc(ResolveInfo::Common);
  ASSERT_FALSE(Sym->isSymbol());
  //  ASSERT_TRUE( sym->isSymbol() );
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_FALSE(Sym->isUndef());
  ASSERT_TRUE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(ResolveInfo::Common == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setDesc(ResolveInfo::Undefined);
  ASSERT_FALSE(Sym->isSymbol());
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());
}

TEST_F(StaticResolverTest, SetUpBinding) {
  ResolveInfo *Sym = make<ResolveInfo>("abc");
  Input *In = make<Input>("a.c", DiagEngine);
  In->setResolvedPath("a.c");
  Sym->setResolvedOrigin(make<InputFile>(In, DiagEngine));
  Sym->setIsSymbol(true);

  //  ASSERT_FALSE( sym->isSymbol() );
  ASSERT_TRUE(Sym->isSymbol());
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(0 == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setBinding(ResolveInfo::Global);
  ASSERT_TRUE(Sym->isSymbol());
  ASSERT_TRUE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(ResolveInfo::Global == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setBinding(ResolveInfo::Weak);
  ASSERT_TRUE(Sym->isSymbol());
  ASSERT_FALSE(Sym->isGlobal());
  ASSERT_TRUE(Sym->isWeak());
  ASSERT_FALSE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(ResolveInfo::Weak == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());

  Sym->setBinding(ResolveInfo::Local);
  ASSERT_TRUE(Sym->isSymbol());
  ASSERT_FALSE(Sym->isGlobal());
  ASSERT_FALSE(Sym->isWeak());
  ASSERT_TRUE(Sym->isLocal());
  ASSERT_FALSE(Sym->isDyn());
  ASSERT_FALSE(Sym->isDefine());
  ASSERT_TRUE(Sym->isUndef());
  ASSERT_FALSE(Sym->isCommon());
  ASSERT_TRUE(ResolveInfo::NoType == Sym->getType());
  ASSERT_TRUE(0 == Sym->getDesc());
  ASSERT_TRUE(ResolveInfo::Local == Sym->getBinding());
  ASSERT_TRUE(0 == Sym->getOther());
}
