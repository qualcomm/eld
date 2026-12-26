//===- INIReader.h---------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_SUPPORT_INIREADER_H
#define ELD_SUPPORT_INIREADER_H

#include "eld/Input/Input.h"
#include "eld/Input/InputFile.h"
#include "eld/PluginAPI/Expected.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/MemoryBuffer.h"
#include <map>
#include <ostream>

namespace eld {
class ReproduceTarReader;

/// \class INIReaderSection
/// \brief Represents a particular section within an ini file
class INIReaderSection {
public:
  INIReaderSection(std::string SectionName) : SectionName(SectionName) {}
  ~INIReaderSection() = default;

  std::string &operator[](std::string Item) { // TODO make this private
    if (Section.find(Item) == Section.end())
      Section[Item] = "";
    return Section[Item];
  }

  friend std::ostream &operator<<(std::ostream &Os, INIReaderSection const &M) {
    for (const auto &Pair : M.Section)
      Os << Pair.first << '=' << Pair.second << "\n";
    return Os;
  }

  bool containsItem(const std::string &Item) const {
    return Section.find(Item) != Section.end();
  }

  void addItem(std::string Item, std::string Value) { Section[Item] = Value; }

  /// \returns a vector of all key value pairs in this section
  std::vector<std::pair<std::string, std::string>> getItems() const;

private:
  std::unordered_map<std::string, std::string> Section;
  std::string SectionName;
};

/// \class INIReader`
/// \brief An ini file reader
class INIReader {
public:
  enum Kind {
    Comment,
    Error,
    KeyValue,
    None,
    Section,
  };

  INIReader(const std::string &FileName) : INIFileName(FileName) {}

  INIReader(const INIReader &) = delete;
  INIReader &operator=(const INIReader &) = delete;

  INIReader() = default;

  ~INIReader() {
    for (auto &s : INISections)
      delete s.second;
  }

  /// Read the file and return true if successful
  eld::Expected<bool>
  readINIFile(const ReproduceTarReader *TarReader = nullptr);

  /// \returns The INIReaderSection associated with a section name
  /// \param section The requested ini section
  INIReaderSection &operator[](std::string Section) {
    if (!INISections[Section])
      INISections[Section] = new INIReaderSection(Section);
    return *INISections[Section];
  }

  /// \return a representation of this ini file in memory, in the form of an
  /// std::ostream for debug purposes
  friend std::ostream &operator<<(std::ostream &Os, const INIReader &M) {
    for (const auto &Section : M.INISections) {
      Os << Section.first().str() << "\n";
      Os << (*Section.second);
    }
    return Os;
  }

  /// \param section section name to check
  /// \returns true if section is found in file otherwise false
  bool containsSection(const std::string &Section) const {
    return INISections.find(Section) != INISections.end();
  }

  /// \param section section name to check
  /// \param item item name to check
  /// \returns true if a sepcified item is fonund in a given ini section
  /// otherwise false
  bool containsItem(const std::string &Section, const std::string &Item) const {
    auto FoundSection = INISections.find(Section);
    return FoundSection != INISections.end() &&
           FoundSection->second->containsItem(Item);
  }

  /// \returns vector of all section names in this file
  std::vector<std::string> getSections() const {
    std::vector<std::string> sectionNames;
    for (llvm::StringRef s : INISections.keys())
      sectionNames.push_back(s.str());
    return sectionNames;
  }

  /// return true if file is non-empty
  explicit operator bool() const { return !empty(); }

  bool empty() const { return INISections.empty(); }

private:
  Kind getKind(llvm::StringRef S) const;

  /// Add a section
  INIReaderSection *addSection(llvm::StringRef Section);

  /// Add Values
  void addValues(INIReaderSection *S, llvm::StringRef KeyValue);

private:
  std::string INIFileName;
  llvm::StringMap<INIReaderSection *> INISections;
};
} // namespace eld

#endif
