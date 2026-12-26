//===- TemplateRelocator.h-------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
// Refer to eld/Target/Relocator.h for additional hooks.
//===----------------------------------------------------------------------===//
#ifndef TEMPLATE_RELOCATION_FACTORY_H
#define TEMPLATE_RELOCATION_FACTORY_H

#include "TemplateLDBackend.h"
#include "eld/Target/Relocator.h"
#include <mutex>

namespace eld {

class ResolveInfo;
class LinkerConfig;

/** \class TemplateRelocator
 *  \brief TemplateRelocator creates and destroys the Template relocations.
 *
 */
class TemplateRelocator : public Relocator {
public:
  TemplateRelocator(TemplateLDBackend &Backend, LinkerConfig &Config,
                    Module &LinkModule);

  Result applyRelocation(Relocation &relocation) override;

  // Handle partial linking
  void partialScanRelocation(Relocation &reloc,
                             const ELFSection &section) override;

  TemplateLDBackend &getTarget() override { return TargetBackend; }

  const TemplateLDBackend &getTarget() const override { return TargetBackend; }

  const char *getName(Relocation::Type type) const override;

  Size getSize(Relocation::Type type) const override;

  uint32_t getNumRelocs() const override;

protected:
  void scanDeferredRelocation(InputFile &Input, Relocation &Reloc,
                              ELFSection &Section,
                              CopyRelocs &CopyRelocSet) override;

private:
  virtual void scanLocalReloc(InputFile &input, Relocation &reloc,
                              eld::IRBuilder &builder, ELFSection &section);

  virtual void scanGlobalReloc(InputFile &input, Relocation &reloc,
                               eld::IRBuilder &builder, ELFSection &section);

private:
  TemplateLDBackend &TargetBackend;
  std::mutex TargetRelocationMutex;
};

} // namespace eld

#endif
