#include "LinkerWrapper.h"
#include "OutputSectionIteratorPlugin.h"
#include "PluginVersion.h"
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace eld::plugin;

// After layout, adds an R_ARM_ABS32 use against "bias" (addend 0) to the only
// GOT slot. The slot's existing content is the implicit addend of that
// relocation.
class DLL_A_EXPORT GOTChunkUse : public OutputSectionIteratorPlugin {
public:
  GOTChunkUse()
      : OutputSectionIteratorPlugin("GOTCHUNKUSE"), GOTSection(nullptr) {}

  void Init(std::string) override {}

  void processOutputSection(OutputSection O) override {
    if (getLinker()->isLinkStateAfterLayout() && O.getName() == ".got")
      GOTSection = O;
  }

  Status Run(bool) override {
    if (!getLinker()->isLinkStateAfterLayout())
      return Status::SUCCESS;

    std::vector<Chunk> Chunks;
    for (LinkerScriptRule R : GOTSection.getLinkerScriptRules())
      for (Chunk C : R.getChunks())
        Chunks.push_back(C);
    if (Chunks.size() != 1) {
      std::cerr << "expected one GOT chunk, found " << Chunks.size() << "\n";
      return Status::ERROR;
    }

    eld::Expected<Symbol> Bias = getLinker()->getSymbol("bias");
    ELDEXP_REPORT_AND_RETURN_ERROR_IF_ERROR(getLinker(), Bias);
    // R_ARM_ABS32 = 2.
    eld::Expected<Use> U =
        getLinker()->createAndAddUse(Chunks.front(), 0, 2, Bias.value(), 0);
    ELDEXP_REPORT_AND_RETURN_ERROR_IF_ERROR(getLinker(), U);
    return Status::SUCCESS;
  }

  void Destroy() override {}
  uint32_t GetLastError() override { return 0; }
  std::string GetLastErrorAsString() override { return "SUCCESS"; }
  std::string GetName() override { return "GOTCHUNKUSE"; }

private:
  OutputSection GOTSection;
};

Plugin *ThisPlugin = nullptr;

extern "C" {
bool DLL_A_EXPORT RegisterAll() {
  ThisPlugin = new GOTChunkUse();
  return true;
}

PluginBase DLL_A_EXPORT *getPlugin(const char *) { return ThisPlugin; }

void DLL_A_EXPORT Cleanup() {
  delete ThisPlugin;
  ThisPlugin = nullptr;
}
}
