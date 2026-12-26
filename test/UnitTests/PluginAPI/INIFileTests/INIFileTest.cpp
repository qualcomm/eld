#include "eld/PluginAPI/LinkerWrapper.h"
#include "gtest/gtest.h"
#include <fstream>

class INIFileTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::remove(TestFileName.c_str());
    std::ofstream TestFile(TestFileName);
    TestFile << "[variables]\n"
             << "asdf=4\n"
             << "bar=2\n"
             << "baz=3\n"
             << "foo=1\n";
    TestFile.close();
  }

  void TearDown() override { std::remove(TestFileName.c_str()); }

  const std::string TestFileName = "TestFile.ini";
};

TEST_F(INIFileTest, MoveOpTest) {
  eld::plugin::INIFile Ini1(TestFileName);
  EXPECT_EQ(Ini1.getValue("variables", "baz"), "3");
  EXPECT_EQ(Ini1.getValue("variables", "foo"), "1");

  // Test move constructor
  eld::plugin::INIFile ini2 = std::move(Ini1);
  EXPECT_TRUE(Ini1.getReader() == nullptr);
  EXPECT_EQ(ini2.getValue("variables", "baz"), "3");
  EXPECT_EQ(ini2.getValue("variables", "foo"), "1");

  // Test move assignment operator
  eld::plugin::INIFile ini3;
  eld::INIReader *ini3oldReader = ini3.getReader();
  ini3 = std::move(ini2);
  EXPECT_TRUE(ini2.getReader() == ini3oldReader);
  EXPECT_EQ(ini3.getValue("variables", "baz"), "3");
  EXPECT_EQ(ini3.getValue("variables", "foo"), "1");
}
