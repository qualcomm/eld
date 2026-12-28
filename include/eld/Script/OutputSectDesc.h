//===- OutputSectDesc.h----------------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//
//
//                     The MCLinker Project
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE-mclinker.txt for details.
//
//===----------------------------------------------------------------------===//
#ifndef ELD_SCRIPT_OUTPUTSECTDESC_H
#define ELD_SCRIPT_OUTPUTSECTDESC_H

#include "eld/Script/Plugin.h"
#include "eld/Script/PluginCmd.h"
#include "eld/Script/StrToken.h"
#include "eld/Script/StringList.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/iterator_range.h"
#include "llvm/BinaryFormat/ELF.h"
#include <string>
#include <vector>

namespace eld {

class Expression;
class ScriptMemoryRegion;

/** \class OutputSectDesc
 *  \brief This class defines the interfaces to output section description.
 */

class OutputSectDesc : public ScriptCommand {
public:
  enum Type {
    LOAD, // ALLOC
    NOLOAD,
    DSECT,
    COPY,
    INFO,
    OVERLAY,
    PROGBITS,
    UNINIT, /* Baremetal: Allow the section to be uninitialized */
    DEFAULT_TYPE = 0XFF
  };

  // Section permisions.
  enum Permissions {
    DEFAULT_PERMISSIONS = 0,
    R = llvm::ELF::SHF_ALLOC,
    RW = llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE,
    RX = llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_EXECINSTR,
    RWX =
        llvm::ELF::SHF_ALLOC | llvm::ELF::SHF_WRITE | llvm::ELF::SHF_EXECINSTR,
  };

  enum Constraint { NO_CONSTRAINT, ONLY_IF_RO, ONLY_IF_RW };

  struct Prolog {
    bool hasVMA() const { return OutputSectionVMA != nullptr; }
    const Expression &getVMA() const {
      assert(hasVMA());
      return *OutputSectionVMA;
    }
    Expression &getVMA() {
      assert(hasVMA());
      return *OutputSectionVMA;
    }

    void setType(Type AssignmentType) { ThisType = AssignmentType; }

    Type getType() const { return ThisType; }

    bool hasFlag() const { return (SectionFlag != DEFAULT_PERMISSIONS); }

    void setFlag(uint32_t Permissions) { SectionFlag = Permissions; }

    uint32_t getFlag() const { return SectionFlag; }

    bool hasLMA() const { return OutputSectionLMA != nullptr; }
    const Expression &getLMA() const {
      assert(hasLMA());
      return *OutputSectionLMA;
    }
    Expression &getLMA() {
      assert(hasLMA());
      return *OutputSectionLMA;
    }
    void setLMA(Expression *LoadAddress) { OutputSectionLMA = LoadAddress; }

    bool hasAlign() const { return Alignment != nullptr; }
    const Expression &getAlign() const {
      assert(hasAlign());
      return *Alignment;
    }
    Expression &getAlign() {
      assert(hasAlign());
      return *Alignment;
    }

    bool hasSubAlign() const { return OutputSectionSubaAlign != nullptr; }
    const Expression &getSubAlign() const {
      assert(hasSubAlign());
      return *OutputSectionSubaAlign;
    }
    Expression &getSubAlign() {
      assert(hasSubAlign());
      return *OutputSectionSubaAlign;
    }

    Constraint getConstraint() const { return SectionConstraint; }

    bool hasPlugin() const { return PluginCmd != nullptr; }

    eld::Plugin *getPlugin() const {
      if (PluginCmd)
        return PluginCmd->getPlugin();
      return ThisPlugin;
    }

    void setPlugin(eld::PluginCmd *P) { PluginCmd = P; }

    void setPlugin(eld::Plugin *P) { ThisPlugin = P; }

    bool operator==(const Prolog &RHS) const {
      /* FIXME: currently I don't check the real content */
      if (this == &RHS)
        return true;
      if (OutputSectionVMA != RHS.OutputSectionVMA)
        return false;
      if (ThisType != RHS.ThisType)
        return false;
      if (OutputSectionLMA != RHS.OutputSectionLMA)
        return false;
      if (Alignment != RHS.Alignment)
        return false;
      if (OutputSectionSubaAlign != RHS.OutputSectionSubaAlign)
        return false;
      if (SectionConstraint != RHS.SectionConstraint)
        return false;
      if (PluginCmd != RHS.PluginCmd)
        return false;
      if (ThisPlugin != RHS.ThisPlugin)
        return false;
      return true;
    }

    void setAlignWithInput() { HasAlignWithInput = true; }

    bool hasAlignWithInput() const { return HasAlignWithInput; }

    Expression *OutputSectionVMA = nullptr;
    Type ThisType = OutputSectDesc::Type::DEFAULT_TYPE;
    uint32_t SectionFlag = OutputSectDesc::Permissions::DEFAULT_PERMISSIONS;
    Expression *OutputSectionLMA = nullptr;
    Expression *Alignment = nullptr;
    Expression *OutputSectionSubaAlign = nullptr;
    Constraint SectionConstraint = OutputSectDesc::Constraint::NO_CONSTRAINT;
    eld::PluginCmd *PluginCmd = nullptr;
    eld::Plugin *ThisPlugin = nullptr;
    bool HasAlignWithInput = false;
  };

  struct Epilog {
    enum class InsertPlacement { None, Before, After };

    bool hasRegion() const { return OutputSectionMemoryRegion != nullptr; }
    const eld::ScriptMemoryRegion &getRegion() const {
      assert(hasRegion());
      return *ScriptVMAMemoryRegion;
    }

    // Return if the VMA region is different from the LMA region
    // We create a fake mapping for LMA region that is the same
    // as the VMA region to assign virtual addresses and physical
    // addresses. If there is a real LMA region, VMA alignment
    // would not enforce LMA alignment as the user requested
    // a specific LMA address
    bool hasLMARegion() const {
      return ((ScriptLMAMemoryRegion != nullptr) &&
              (ScriptLMAMemoryRegion != ScriptVMAMemoryRegion));
    }

    const eld::ScriptMemoryRegion &getLMARegion() const {
      assert(hasLMARegion());
      return *ScriptLMAMemoryRegion;
    }

    eld::ScriptMemoryRegion &getRegion() {
      assert(hasRegion());
      return *ScriptVMAMemoryRegion;
    }

    eld::ScriptMemoryRegion &getLMARegion() { return *ScriptLMAMemoryRegion; }

    llvm::StringRef getVMARegionName() const {
      if (!OutputSectionMemoryRegion)
        return llvm::StringRef();
      return OutputSectionMemoryRegion->getName();
    }

    llvm::StringRef getLMARegionName() const {
      if (!OutputSectionLMARegion)
        return llvm::StringRef();
      return OutputSectionLMARegion->getName();
    }

    bool hasPhdrs() const {
      return (ScriptPhdrs != nullptr && !(ScriptPhdrs->empty()));
    }
    StringList *getPhdrs() const {
      assert(hasPhdrs());
      return ScriptPhdrs;
    }

    bool hasFillExp() const { return FillExpression != nullptr; }

    Expression *getFillExp() const { return FillExpression; }

    bool hasInsert() const {
      return InsertPosition != InsertPlacement::None && InsertTarget != nullptr;
    }

    InsertPlacement getInsertPlacement() const { return InsertPosition; }

    const StrToken *getInsertTarget() const { return InsertTarget; }

    void setInsert(InsertPlacement Placement, const StrToken *Target) {
      InsertPosition = Placement;
      InsertTarget = Target;
    }

    // FIXME : remove this if not needed
    bool operator==(const Epilog &RHS) const {
      /* FIXME: currently I don't check the real content */
      if (this == &RHS)
        return true;
      if (OutputSectionMemoryRegion != RHS.OutputSectionMemoryRegion)
        return false;
      if (OutputSectionLMARegion != RHS.OutputSectionLMARegion)
        return false;
      if (ScriptPhdrs != RHS.ScriptPhdrs)
        return false;
      if (FillExpression != RHS.FillExpression)
        return false;
      if (InsertPosition != RHS.InsertPosition)
        return false;
      if (InsertTarget != RHS.InsertTarget)
        return false;
      return true;
    }

    void setRegion(ScriptMemoryRegion *S, const StrToken *R) {
      ScriptVMAMemoryRegion = S;
      OutputSectionMemoryRegion = R;
    }

    void setLMARegion(ScriptMemoryRegion *S, const StrToken *R) {
      ScriptLMAMemoryRegion = S;
      OutputSectionLMARegion = R;
    }

    const StrToken *OutputSectionMemoryRegion = nullptr;
    const StrToken *OutputSectionLMARegion = nullptr;
    ScriptMemoryRegion *ScriptVMAMemoryRegion = nullptr;
    ScriptMemoryRegion *ScriptLMAMemoryRegion = nullptr;
    mutable StringList *ScriptPhdrs = nullptr;
    Expression *FillExpression = nullptr;
    InsertPlacement InsertPosition = InsertPlacement::None;
    const StrToken *InsertTarget = nullptr;
  };

  typedef std::vector<ScriptCommand *> OutputSectCmds;
  using OutputSectCmdRange = llvm::iterator_range<OutputSectCmds::iterator>;
  using OutputSectCmdConstRange =
      llvm::iterator_range<OutputSectCmds::const_iterator>;

public:
  OutputSectDesc(const std::string &Name);

  OutputSectCmdRange getCommands() {
    return llvm::make_range(OutputSectionCommands.begin(),
                            OutputSectionCommands.end());
  }
  OutputSectCmdConstRange getCommands() const {
    return llvm::make_range(OutputSectionCommands.begin(),
                            OutputSectionCommands.end());
  }

  const ScriptCommand *front() const { return OutputSectionCommands.front(); }
  ScriptCommand *front() { return OutputSectionCommands.front(); }
  const ScriptCommand *back() const { return OutputSectionCommands.back(); }
  ScriptCommand *back() { return OutputSectionCommands.back(); }

  std::string getName() const { return Name; }

  size_t size() const { return OutputSectionCommands.size(); }

  bool empty() const { return OutputSectionCommands.empty(); }

  void dump(llvm::raw_ostream &Outs) const override;

  void dumpOnlyThis(llvm::raw_ostream &Outs) const override;

  static bool classof(const ScriptCommand *LinkerScriptCommand) {
    return LinkerScriptCommand->getKind() == ScriptCommand::OUTPUT_SECT_DESC;
  }

  eld::Expected<void> activate(Module &CurModule,
                               LinkerConfig &Config) override;

  void pushBack(ScriptCommand *Command) override;

  void setProlog(const Prolog &Prolog);

  eld::Expected<void> setEpilog(const Epilog &Epilog);

  const Prolog &getProlog() const { return OutputSectDescProlog; }

  const Epilog &getEpilog() const { return OutputSectDescEpilog; }

  Prolog &getProlog() { return OutputSectDescProlog; }

  Epilog &getEpilog() { return OutputSectDescEpilog; }

  void dumpEpilogue(llvm::raw_ostream &Outs) const;

private:
  OutputSectCmds OutputSectionCommands;
  std::string Name;
  Prolog OutputSectDescProlog;
  Epilog OutputSectDescEpilog;
};

} // namespace eld

#endif
