//===- ExcludeFiles.h------------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef ELD_SCRIPT_EXCLUDEFILES_H
#define ELD_SCRIPT_EXCLUDEFILES_H

#include "eld/Config/Config.h"
#include "llvm/ADT/iterator_range.h"
#include <cstdint>
#include <vector>

namespace eld {

class WildcardPattern;

/** \class StringList
 *  \brief This class defines the interfaces to StringList.
 */

class ExcludePattern {
public:
  struct Spec {
    Spec(WildcardPattern *A, WildcardPattern *F, bool NonArchiveFile)
        : ArchiveLibraryNamePattern(A), FileNamePattern(F),
          IsNonArchiveFile(NonArchiveFile) {}
    WildcardPattern *ArchiveLibraryNamePattern;
    WildcardPattern *FileNamePattern;
    bool IsNonArchiveFile;
  };

  explicit ExcludePattern(WildcardPattern *Archive = nullptr,
                          WildcardPattern *File = nullptr,
                          bool NonArchiveFile = false)
      : InputSpec(Archive, File, NonArchiveFile) {}

  bool isArchive() const { return getArchivePattern() != nullptr; }
  bool isFile() const { return getFilePattern() != nullptr; }
  bool isFileInArchive() const { return isArchive() && isFile(); }
  bool isNonArchiveFile() const { return InputSpec.IsNonArchiveFile; }
  WildcardPattern *getArchivePattern() const {
    return InputSpec.ArchiveLibraryNamePattern;
  }
  WildcardPattern *getFilePattern() const { return InputSpec.FileNamePattern; }

  ~ExcludePattern() {}
  Spec InputSpec;
};

class ExcludeFiles {
public:
  typedef std::vector<ExcludePattern *> ExcludeFileList;
  using ExcludePatternRange = llvm::iterator_range<ExcludeFileList::iterator>;
  using ExcludePatternConstRange =
      llvm::iterator_range<ExcludeFileList::const_iterator>;

  ExcludeFiles();
  /// Creates an ExcludeFiles object by joining ExcludeFiles EF1 and EF2.
  ExcludeFiles(const ExcludeFiles *EF1, const ExcludeFiles *EF2);
  ExcludeFiles(const ExcludeFiles &) = default;

public:
  ExcludePatternRange getPatternRange() {
    return llvm::make_range(ExcludeFilesRule.begin(), ExcludeFilesRule.end());
  }
  ExcludePatternConstRange getPatternRange() const {
    return llvm::make_range(ExcludeFilesRule.begin(), ExcludeFilesRule.end());
  }

  const ExcludePattern *front() const { return ExcludeFilesRule.front(); }
  ExcludePattern *front() { return ExcludeFilesRule.front(); }
  const ExcludePattern *back() const { return ExcludeFilesRule.back(); }
  ExcludePattern *back() { return ExcludeFilesRule.back(); }

  bool empty() const { return ExcludeFilesRule.empty(); }

  uint32_t size() const { return ExcludeFilesRule.size(); }

  void pushBack(ExcludePattern *Pattern);

  ~ExcludeFiles();

private:
  ExcludeFileList ExcludeFilesRule;
};

} // namespace eld

#endif
