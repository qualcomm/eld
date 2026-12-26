//===- SymbolResolutionTest.cpp-----------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//

#include "SymbolResolutionTest.h"
#include "LinkerWrapper.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Core/LinkerScript.h"
#include "eld/Core/Module.h"
#include "eld/Diagnostics/DiagnosticEngine.h"
#include "eld/Fragment/Fragment.h"
#include "eld/Input/BitcodeFile.h"
#include "eld/Input/ELFDynObjectFile.h"
#include "eld/Input/ELFObjectFile.h"
#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/Object/LinkerSectionKind.h"
#include "eld/Readers/BitcodeReader.h"
#include "eld/Readers/ELFSection.h"
#include "eld/SymbolResolver/IRBuilder.h"
#include "eld/SymbolResolver/ResolveInfo.h"
#include "eld/Target/GNULDBackend.h"
#include "eld/Target/TargetInfo.h"
#include "llvm/BinaryFormat/ELF.h"
#include "gtest/gtest.h"

using namespace eld;

SymbolResolutionTest::SymbolResolutionTest() {
  DiagEngine = make<DiagnosticEngine>(/*useColor=*/false);
  Config = make<LinkerConfig>(DiagEngine);
  LinkerScript *LScript = make<LinkerScript>(*Config);
  Module = make<eld::Module>(*LScript, *Config, /*layoutInfo=*/nullptr);
  IrBuilder = make<IRBuilder>(*Module, *Config);
}

SymbolResolutionTest::~SymbolResolutionTest() = default;

void SymbolResolutionTest::SetUp() {}
void SymbolResolutionTest::TearDown() {}

TEST_F(SymbolResolutionTest, StaticSymbolResolution) {
  Input *In1 = make<Input>("a.o", DiagEngine);
  InputFile *InFile1 = make<ELFObjectFile>(In1, DiagEngine);
  ELFSection *Sect1 =
      make<ELFSection>(LinkerSectionKind::Regular, ".data.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooWeak = IrBuilder->addSymbol(
      *InFile1, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Weak, /*size=*/12, /*value=*/0x10, Sect1,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooWeak != nullptr);
  ASSERT_TRUE(SymFooWeak->getResolveInfo()->getOutputSymbol() == SymFooWeak);
  ASSERT_EQ(SymFooWeak->getResolveInfo()->getOutputSymbol()->getValue(),
            static_cast<uint64_t>(0x10));

  Input *In2 = make<Input>("b.o", DiagEngine);
  InputFile *InFile2 = make<ELFObjectFile>(In2, DiagEngine);
  ELFSection *Sect2 =
      make<ELFSection>(LinkerSectionKind::Common, ".bss.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_NOBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooCommon = IrBuilder->addSymbol(
      *InFile2, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Common,
      ResolveInfo::Binding::Global, /*size=*/10, /*value=*/0x0, Sect2,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooCommon->getResolveInfo()->getOutputSymbol() ==
              SymFooCommon);
  ASSERT_TRUE(SymFooWeak->getResolveInfo()->getOutputSymbol() == SymFooCommon);
  ASSERT_TRUE(SymFooCommon->getResolveInfo() == SymFooWeak->getResolveInfo());
  ASSERT_EQ(SymFooCommon->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x0));

  Input *In3 = make<Input>("c.o", DiagEngine);
  InputFile *InFile3 = make<ELFObjectFile>(In3, DiagEngine);
  ELFSection *Sect3 =
      make<ELFSection>(LinkerSectionKind::Regular, ".data.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooGlobalDef = IrBuilder->addSymbol(
      *InFile3, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Global, /*size=*/10, /*value=*/0x30, Sect3,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooGlobalDef->getResolveInfo()->getOutputSymbol() ==
              SymFooGlobalDef);
  ASSERT_TRUE(SymFooGlobalDef->getResolveInfo() ==
              SymFooCommon->getResolveInfo());
  ASSERT_EQ(SymFooGlobalDef->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x30));
}

TEST_F(SymbolResolutionTest, CommonSymbolResolution) {
  Input *In1 = make<Input>("a.o", DiagEngine);
  InputFile *InFile1 = make<ELFObjectFile>(In1, DiagEngine);
  ELFSection *Sect1 =
      make<ELFSection>(LinkerSectionKind::Common, ".bss.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_NOBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooCommon50 = IrBuilder->addSymbol(
      *InFile1, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Common,
      ResolveInfo::Binding::Global, /*size=*/50, /*value=*/0x0, Sect1,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooCommon50 != nullptr);
  ASSERT_TRUE(SymFooCommon50->getResolveInfo()->getOutputSymbol() ==
              SymFooCommon50);

  Input *In2 = make<Input>("b.o", DiagEngine);
  InputFile *InFile2 = make<ELFObjectFile>(In2, DiagEngine);
  ELFSection *Sect2 =
      make<ELFSection>(LinkerSectionKind::Common, ".bss.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_NOBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooCommon10 = IrBuilder->addSymbol(
      *InFile2, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Common,
      ResolveInfo::Binding::Global, /*size=*/10, /*value=*/0x20, Sect2,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooCommon10 != nullptr);
  ASSERT_TRUE(SymFooCommon10->getResolveInfo()->getOutputSymbol() ==
              SymFooCommon50);
  ASSERT_TRUE(SymFooCommon10->getResolveInfo() ==
              SymFooCommon50->getResolveInfo());

  Input *In3 = make<Input>("c.o", DiagEngine);
  InputFile *InFile3 = make<ELFObjectFile>(In3, DiagEngine);
  ELFSection *Sect3 =
      make<ELFSection>(LinkerSectionKind::Common, ".bss.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE, 0, 0,
                       llvm::ELF::SHT_NOBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooCommon200 = IrBuilder->addSymbol(
      *InFile3, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Common,
      ResolveInfo::Binding::Global, /*size=*/200, /*value=*/0x0, Sect3,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooCommon200 != nullptr);
  ASSERT_TRUE(SymFooCommon200->getResolveInfo()->getOutputSymbol() ==
              SymFooCommon200);
  ASSERT_TRUE(SymFooCommon200->getResolveInfo() ==
              SymFooCommon10->getResolveInfo());
}

TEST_F(SymbolResolutionTest, DynamicSymbolResolution) {
  Input *In1 = make<Input>("a.o", DiagEngine);
  InputFile *InFile1 = make<ELFDynObjectFile>(In1, DiagEngine);
  ELFSection *Sect1 =
      make<ELFSection>(LinkerSectionKind::Regular, ".text.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooDyn1 = IrBuilder->addSymbol(
      *InFile1, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Global, /*size=*/12, /*value=*/0x10, Sect1,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooDyn1 != nullptr);
  ASSERT_TRUE(SymFooDyn1->getResolveInfo()->getOutputSymbol() == nullptr);
  ASSERT_EQ(SymFooDyn1->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x10));

  Input *In2 = make<Input>("b.o", DiagEngine);
  InputFile *InFile2 = make<ELFObjectFile>(In2, DiagEngine);
  LDSymbol *SymFooUndef = IrBuilder->addSymbol(
      *InFile2, "foo", ResolveInfo::Type::Function,
      ResolveInfo::Desc::Undefined, ResolveInfo::Binding::Global, /*size=*/10,
      /*value=*/0x0, /*section=*/nullptr, ResolveInfo::Visibility::Default,
      /*isPostLTOPhase=*/false, /*shndx=*/0,
      /*idx=*/1);
  ASSERT_TRUE(SymFooUndef != nullptr);
  ASSERT_TRUE(SymFooUndef->getResolveInfo()->getOutputSymbol() == SymFooDyn1);
  ASSERT_TRUE(SymFooUndef->getResolveInfo() == SymFooDyn1->getResolveInfo());
  ASSERT_EQ(SymFooUndef->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x10));
  ASSERT_TRUE(SymFooUndef->getResolveInfo()->getResolvedOrigin() == InFile1);

  Input *In3 = make<Input>("c.o", DiagEngine);
  InputFile *InFile3 = make<ELFDynObjectFile>(In3, DiagEngine);
  ELFSection *Sect3 =
      make<ELFSection>(LinkerSectionKind::Regular, ".text.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooDyn2 = IrBuilder->addSymbol(
      *InFile3, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Global, /*size=*/10,
      /*value=*/0x30, Sect3, ResolveInfo::Visibility::Default,
      /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooDyn2->getResolveInfo()->getOutputSymbol() == SymFooDyn1);
  ASSERT_TRUE(SymFooDyn2->getResolveInfo() == SymFooUndef->getResolveInfo());
  ASSERT_EQ(SymFooDyn2->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x10));
  ASSERT_TRUE(SymFooDyn2->getResolveInfo()->getResolvedOrigin() == InFile1);
}
TEST_F(SymbolResolutionTest, LTOSymbolResolution) {
  Input *In1 = make<Input>("a.o", DiagEngine);
  InputFile *InFile1 = make<ELFObjectFile>(In1, DiagEngine);
  ELFSection *Sect1 =
      make<ELFSection>(LinkerSectionKind::Regular, ".text.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooBitcode = IrBuilder->addSymbol(
      *InFile1, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Global, /*size=*/12, /*value=*/0x10, Sect1,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/false, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooBitcode != nullptr);
  ASSERT_TRUE(SymFooBitcode->getResolveInfo()->getOutputSymbol() ==
              SymFooBitcode);
  ASSERT_EQ(SymFooBitcode->getResolveInfo()->getValue(),
            static_cast<uint64_t>(0x10));

  SymFooBitcode->getResolveInfo()->setInBitCode(true);

  Input *In2 = make<Input>("b.o", DiagEngine);
  InputFile *InFile2 = make<ELFObjectFile>(In2, DiagEngine);
  ELFSection *Sect2 =
      make<ELFSection>(LinkerSectionKind::Regular, ".text.foo",
                       llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR, 0, 0,
                       llvm::ELF::SHT_PROGBITS, 0, nullptr, 0, 0);
  LDSymbol *SymFooLTOObject = IrBuilder->addSymbol(
      *InFile2, "foo", ResolveInfo::Type::Function, ResolveInfo::Desc::Define,
      ResolveInfo::Binding::Global, /*size=*/12, /*value=*/0x10, Sect2,
      ResolveInfo::Visibility::Default, /*isPostLTOPhase=*/true, /*shndx=*/1,
      /*idx=*/1);
  ASSERT_TRUE(SymFooLTOObject != nullptr);
  ASSERT_TRUE(SymFooLTOObject->getResolveInfo()->getOutputSymbol() ==
              SymFooLTOObject);
  ASSERT_TRUE(SymFooLTOObject->getResolveInfo() ==
              SymFooBitcode->getResolveInfo());
  ASSERT_TRUE(SymFooLTOObject->getResolveInfo()->isBitCode() == false);
}
