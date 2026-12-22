//===- LinkerDriverTest.cpp
//-------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//
#include "eld/Driver/Driver.h"
#include "eld/Driver/GnuLdDriver.h"
#include "gtest/gtest.h"
using namespace eld;

class DriverTest : public ::testing::Test {
protected:
  virtual void SetUp() {}
  virtual void TearDown() {}
};

//==========================================================================//
// Testcases
//
TEST_F(DriverTest, InvalidTarget) {
  Driver *driver = new Driver(DriverFlavor::Invalid);
  ASSERT_EQ(driver->getLinkerDriver(), nullptr);
  delete driver;
}

TEST_F(DriverTest, ValidTarget) {
  Driver *driver = new Driver(DriverFlavor::Hexagon);
  ASSERT_NE(driver->getLinkerDriver(), nullptr);
  delete driver;
}

TEST(LinkerConfigTest, HasMappingForHash) {
  Driver LinkerDriver;
  LinkerConfig &Config = LinkerDriver.getConfig();
  Config.addMapping("libfoo.a", "Archives/libfoo.a.123");

  EXPECT_TRUE(Config.hasMappingForHash("Archives/libfoo.a.123"));
  EXPECT_FALSE(Config.hasMappingForHash("libfoo.a"));
  EXPECT_FALSE(Config.hasMappingForHash("Archives/libfoo.a.456"));
}
