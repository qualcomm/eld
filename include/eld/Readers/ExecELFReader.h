//===- ExecELFReader.h-----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//


#ifndef ELD_READERS_EXECELFREADER_H
#define ELD_READERS_EXECELFREADER_H
#include "eld/Readers/ELFReader.h"

namespace eld {
template <class ELFT> class ExecELFReader : public ELFReader<ELFT> {
public:
  ExecELFReader(const ExecELFReader &) = default;
  ExecELFReader(ExecELFReader &&) noexcept = default;

  ExecELFReader &operator=(const ExecELFReader &) = delete;
  ExecELFReader &operator=(ExecELFReader &) = delete;

  static eld::Expected<std::unique_ptr<ExecELFReader<ELFT>>>
  Create(LinkerConfig &Config, Module &module, InputFile &inputFile);

  /// Creates refined section headers by reading raw section headers.
  ///
  /// This function also adds references to all the created refined section
  /// headers in the input file.
  eld::Expected<bool> readSectionHeaders() override;

  /// Create an eld::ELFSection object for the raw section rawSectHdr.
  eld::Expected<ELFSection *>
  createSection(typename ELFReader<ELFT>::Elf_Shdr rawSectHdr) override;

protected:
  explicit ExecELFReader(LinkerConfig &Config, Module &module,
                         InputFile &inputFile,
                         plugin::DiagnosticEntry &diagEntry);
};
} // namespace eld

#endif
