//===- INIWriter.h---------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_SUPPORT_INIWRITER_H
#define ELD_SUPPORT_INIWRITER_H

#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include <map>
#include <sstream>

namespace eld {

/// \class INISection
/// \brief Represents a particular section within an ini file
class INISection {
public:
  INISection() = default;

  ~INISection() = default;

  /// Add a pair to this section
  /// \param item ini item key
  /// \returns the associated value for item as an std::string
  std::string &operator[](std::string Item) {
    if (Section.find(Item) == Section.end())
      Section[Item] = "";
    return Section[Item];
  }

  /// \returns layout of this INISection in the form of an std::ostream
  friend std::ostream &operator<<(std::ostream &Os, INISection const &M) {
    for (auto pair : M.Section)
      Os << pair.first << '=' << pair.second << "\n";
    return Os;
  }

private:
  std::map<std::string, std::string> Section;
};

/// \class INIWriter
/// \brief ini file writer
class INIWriter {
public:
  INIWriter() = default;

  INIWriter(const INIWriter &) = delete;
  INIWriter &operator=(const INIWriter &) = delete;

  ~INIWriter() {
    for (auto &section : Ini)
      delete section.second;
  }

  /// Utility function for writing output
  llvm::raw_ostream &getOutputStream() const {
    if (File) {
      File->flush();
      return *File;
    }
    return llvm::errs();
  }

  /// \returns layout of this ini file in the form of an std::ostream
  friend std::ostream &operator<<(std::ostream &Os, INIWriter const &M) {
    for (auto &section : M.Ini) {
      Os << "[" << section.first << "]\n";
      Os << *section.second;
      Os << "\n";
    }
    return Os;
  }

  /// Write this ini file to disk
  /// \param filename output file name
  std::error_code writeFile(llvm::StringRef Filename) {
    if (File == nullptr) {
      std::error_code error;
      File = std::unique_ptr<llvm::raw_fd_ostream>(
          new llvm::raw_fd_ostream(Filename, error, llvm::sys::fs::OF_None));
      if (error)
        return error;
    }
    std::stringstream Ss;
    Ss << *this;
    getOutputStream() << Ss.str();
    getOutputStream().flush();
    return std::error_code();
  }

  /// create a section in the ini file
  /// \param section name of the section
  /// \returns an INISection
  INISection &operator[](std::string Section) {
    if (Ini[Section] == nullptr)
      Ini[Section] = new INISection();
    return *Ini[Section];
  }

private:
  std::map<std::string, INISection *> Ini;
  std::unique_ptr<llvm::raw_fd_ostream> File = nullptr;
};
} // namespace eld

#endif
