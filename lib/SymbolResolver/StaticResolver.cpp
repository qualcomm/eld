//===- StaticResolver.cpp--------------------------------------------------===//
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

#include "eld/SymbolResolver/StaticResolver.h"
#include "eld/Config/GeneralOptions.h"
#include "eld/Config/LinkerConfig.h"
#include "eld/Diagnostics/DiagnosticPrinter.h"
#include "eld/Input/InputFile.h"
#include "eld/Support/MsgHandling.h"
#include "eld/SymbolResolver/LDSymbol.h"
#include "llvm/ADT/CachedHashString.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/Compiler.h"

using namespace eld;

namespace {
llvm::DenseSet<llvm::CachedHashStringRef> CommonBCSet;
} // namespace

//==========================
// StaticResolver
StaticResolver::~StaticResolver() = default;

bool StaticResolver::resolve(ResolveInfo &OldSymbol,
                             const ResolveInfo &NewSymbol, bool &CurOverride,
                             LDSymbol::ValueType Value, LinkerConfig *Config,
                             bool IsPostLtoPhase) const {
  const bool TraceSymbols = Config->getPrinter()->traceSymbols();
  const bool WarnCommon = Config->getOptions().getWarnCommon();

  /* The state table itself.
   * The first index is a link_row and the second index is a bfd_link_hash_type.
   *
   * Cs -> all rest kind of common (d_C, wd_C)
   * Is -> all kind of indirect
   */
  // clang-format off
  static const enum LinkAction LinkAction[LAST_ORD][LAST_ORD] =
  {
    /* new\old  U       w_U     d_U    wd_U   D      w_D    d_D    wd_D   C      w_C,   Cs,    */
    /* U    */ {NOACT,  UND,    UND,   UND,   NOACT, NOACT, DUND,  DUND,  NOACT, NOACT, NOACT },
    /* w_U  */ {NOACT,  NOACT,  NOACT, WEAK,  NOACT, NOACT, DUNDW, DUNDW, NOACT, NOACT, NOACT },
    /* d_U  */ {NOACT,  NOACT,  NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT },
    /* wd_U */ {NOACT,  NOACT,  NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT },
    /* D    */ {DEF,    DEF,    DEF,   DEF,   MDEF,  DEF,   DEF,   DEF,   CDEF,  CDEF,  CDEF  },
    /* w_D  */ {DEFW,   DEFW,   DEFW,  DEFW,  NOACT, NOACT, DEFW,  DEFW,  NOACT, NOACT, NOACT },
    /* d_D  */ {MDEFD,  MDEFD,  DEFD,  DEFD,  NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT },
    /* wd_D */ {MDEFWD, MDEFWD, DEFWD, DEFWD, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT },
    /* C    */ {COM,    COM,    COM,   COM,   CREF,  COM,   COM,   COM,   MBIG,  COM,   BIG   },
    /* w_C  */ {COM,    COM,    COM,   COM,   NOACT, NOACT, NOACT, NOACT, NOACT, NOACT, NOACT },
    /* Cs   */ {COM,    COM,    COM,   COM,   NOACT, NOACT, NOACT, NOACT, MBIG,  MBIG,  MBIG  },
  };
  // clang-format on

  // Special cases:
  // * when a dynamic defined symbol meets a dynamic weak defined symbol, act
  //   noting.
  // * when a undefined symbol meets a dynamic defined symbol, override by
  //   dynamic defined first, then recover back to undefined symbol later.
  // * when a dynamic defined symbol meets a undefined symbol or a weak
  //   undefined symbol, do not override, instead of marking.
  // * When a undefined symbol meets a dynamic defined symbol or a weak
  //   undefined symbol meets a dynamic defined symbol, should override.
  // * When a common symbol meets a weak common symbol, adjust the size of

  unsigned int Row = getOrdinate(NewSymbol);
  unsigned int Col = getOrdinate(OldSymbol);
  bool IsOldBitCode = OldSymbol.isBitCode();
  bool IsNewBitCode = NewSymbol.isBitCode();

  bool Cycle = false;
  CurOverride = false;
  enum LinkAction Action;

  do {
    Cycle = false;
    Action = LinkAction[Row][Col];

    switch (Action) {
    case FAIL: { /* abort.  */
      Config->raise(Diag::fail_sym_resolution) << __FILE__ << __LINE__;
      return false;
    }
    case NOACT: { /* no action.  */
      CurOverride = false;
      if (!IsPostLtoPhase) {
        if (!IsNewBitCode && IsOldBitCode && !OldSymbol.isUndef())
          OldSymbol.shouldPreserve(true);
        else if (OldSymbol.isUndef() && !IsNewBitCode && NewSymbol.isUndef())
          // If there are two undefined symbols one in bitcode and the other
          // undefined symbol in ELF, we should preserve the symbol if there
          // is a definition in ELF.
          OldSymbol.setInBitCode(false);
      }
      if (!OldSymbol.isDyn())
        OldSymbol.overrideVisibility(NewSymbol);
      if (OldSymbol.canBePreemptible() && NewSymbol.isDyn() &&
          NewSymbol.canBePreemptible())
        OldSymbol.setExportToDyn();
      break;
    }
    case UND:   /* override by symbol undefined symbol.  */
    case WEAK:  /* override by symbol weak undefined.  */
    case DEF:   /* override by symbol defined.  */
    case DEFW:  /* override by symbol weak defined.  */
    case DEFD:  /* override by symbol dynamic defined.  */
    case DEFWD: /* override by symbol dynamic weak defined. */
    case COM: { /* override by symbol common defined.  */
      CurOverride = true;
      if (!IsPostLtoPhase) {
        // If the old symbol is weak and the new symbol is a defined symbol,
        // we should not preserve the old symbol. We should make sure that they
        // are not common symbols.
        if (!OldSymbol.isCommon() && !NewSymbol.isCommon()) {
          if (OldSymbol.isWeak() && !NewSymbol.isWeak() && IsOldBitCode &&
              !IsNewBitCode) {
            OldSymbol.setInBitCode(false);
            OldSymbol.shouldPreserve(false);
          }
        }
        if (!IsOldBitCode && IsNewBitCode && OldSymbol.isUndef())
          OldSymbol.shouldPreserve(true);
        if (!IsNewBitCode && OldSymbol.isBitCode() && !OldSymbol.isUndef())
          OldSymbol.shouldPreserve(true);
        if (IsNewBitCode && !NewSymbol.isUndef() && !IsOldBitCode)
          OldSymbol.shouldPreserve(true);
      }
      OldSymbol.override(NewSymbol);
      if (!OldSymbol.isDyn())
        OldSymbol.overrideVisibility(NewSymbol);
      if (TraceSymbols) {
        Config->raise(Diag::adding_new_sym)
            << getOrdinateDesc(Row) << NewSymbol.getNameData();
        Config->raise(Diag::overriding_old_sym)
            << OldSymbol.getNameData() << getOrdinateDesc(Col)
            << NewSymbol.getNameData();
      }
      break;
    }
    case MDEFD:    /* mark symbol dynamic defined.  */
    case MDEFWD: { /* mark symbol dynamic weak defined.  */
      if (TraceSymbols)
        Config->raise(Diag::marking_sym)
            << OldSymbol.getNameData() << getOrdinateDesc(Row);

      if (OldSymbol.getVisibility() != ResolveInfo::Default) {
        Cycle = true;
        Row = 0;
        Col = 0;
        break;
      }
      bool IsOldWeakUndef = OldSymbol.isWeakUndef();
      OldSymbol.override(NewSymbol);
      if (IsOldWeakUndef)
        OldSymbol.setBinding(ResolveInfo::Weak);
      Config->raise(Diag::mark_dynamic_defined) << OldSymbol.getNameData();
      CurOverride = true;
      break;
    }
    case DUND:
    case DUNDW: {
      OldSymbol.setVisibility(NewSymbol.getVisibility());
      CurOverride = false;
      if (TraceSymbols) {
        Config->raise(Diag::override_dyn_sym)
            << OldSymbol.getNameData() << OldSymbol.getResolvedOrigin()
            << getOrdinateDesc(Row);
      }
      break;
    }
    case CREF: { /* Possibly warn about common reference to defined symbol.  */
      // A common symbol does not override a definition.
      if (WarnCommon)
        Config->raise(Diag::common_symbol_doesnot_override_definition)
            << OldSymbol.getNameData()
            << OldSymbol.getResolvedOrigin()->getInput()->decoratedPath()
            << NewSymbol.getResolvedOrigin()->getInput()->decoratedPath();
      OldSymbol.overrideVisibility(NewSymbol);
      if (!IsPostLtoPhase && !IsNewBitCode && IsOldBitCode)
        OldSymbol.shouldPreserve(true);
      CurOverride = false;
      break;
    }
    case CDEF: { /* redefine existing common symbol.  */
      // We've seen a common symbol and now we see a definition.  The
      // definition overrides.
      //
      if (!IsPostLtoPhase && ((IsNewBitCode && !NewSymbol.isUndef()) ||
                              (IsOldBitCode ^ IsNewBitCode))) {
        CommonBCSet.insert(llvm::CachedHashStringRef(OldSymbol.getNameData()));
        OldSymbol.shouldPreserve(true);
      }
      if (WarnCommon)
        Config->raise(Diag::comm_override_by_definition)
            << OldSymbol.getNameData()
            << OldSymbol.getResolvedOrigin()->getInput()->decoratedPath()
            << NewSymbol.getResolvedOrigin()->getInput()->decoratedPath();
      OldSymbol.override(NewSymbol);
      OldSymbol.overrideVisibility(NewSymbol);
      CurOverride = true;
      break;
    }
    case BIG: { /* override by symbol common using largest size.  */
      if (WarnCommon)
        Config->raise(Diag::comm_override_by_comm)
            << OldSymbol.getNameData()
            << OldSymbol.getResolvedOrigin()->getInput()->decoratedPath()
            << NewSymbol.getResolvedOrigin()->getInput()->decoratedPath();
      if (OldSymbol.getSize() < NewSymbol.getSize()) {
        OldSymbol.setSize(NewSymbol.getSize());
        OldSymbol.setInBitCode(NewSymbol.isBitCode());
        OldSymbol.setResolvedOrigin(NewSymbol.getResolvedOrigin());
      }
      if (!IsPostLtoPhase && (IsOldBitCode ^ IsNewBitCode)) {
        CommonBCSet.insert(llvm::CachedHashStringRef(OldSymbol.getNameData()));
        OldSymbol.shouldPreserve(true);
      }
      OldSymbol.overrideAttributes(NewSymbol);
      OldSymbol.overrideVisibility(NewSymbol);
      CurOverride = true;
      if (TraceSymbols)
        Config->raise(Diag::override_common_sym)
            << OldSymbol.getNameData() << OldSymbol.getSize();
      break;
    }
    case MBIG: { /* mark common symbol by larger size. */
      if (WarnCommon)
        Config->raise(Diag::comm_override_by_comm)
            << OldSymbol.getNameData()
            << OldSymbol.getResolvedOrigin()->getInput()->decoratedPath()
            << NewSymbol.getResolvedOrigin()->getInput()->decoratedPath();
      if (OldSymbol.getSize() < NewSymbol.getSize()) {
        OldSymbol.setSize(NewSymbol.getSize());
        OldSymbol.setInBitCode(NewSymbol.isBitCode());
        OldSymbol.setResolvedOrigin(NewSymbol.getResolvedOrigin());
        CurOverride = true;
      } else
        CurOverride = false;
      if (!IsPostLtoPhase && (IsOldBitCode ^ IsNewBitCode)) {
        CommonBCSet.insert(llvm::CachedHashStringRef(OldSymbol.getNameData()));
        OldSymbol.shouldPreserve(true);
      }
      OldSymbol.overrideVisibility(NewSymbol);
      if (TraceSymbols)
        Config->raise(Diag::mark_common_sym)
            << OldSymbol.getNameData() << OldSymbol.getSize();
      break;
    }
    case MDEF: { /* multiple definition error.  */
      if (OldSymbol.isDefine() && NewSymbol.isDefine() &&
          OldSymbol.isAbsolute() && NewSymbol.isAbsolute() &&
          (OldSymbol.getDesc() == NewSymbol.getDesc() ||
           OldSymbol.getDesc() == ResolveInfo::NoType ||
           NewSymbol.getDesc() == ResolveInfo::NoType)) {
        if (OldSymbol.getOutputSymbol()->getValue() == Value) {
          CurOverride = true;
          OldSymbol.override(NewSymbol);
          OldSymbol.overrideVisibility(NewSymbol);

          break;
        }
        Config->raise(Diag::multiple_absolute_definitions)
            << NewSymbol.getNameData()
            << OldSymbol.getOutputSymbol()->getValue() << Value;
        break;
      }
      Config->raise(Diag::multiple_definitions)
          << OldSymbol.getNameData()
          << OldSymbol.getResolvedOrigin()->getInput()->decoratedPath()
          << NewSymbol.getResolvedOrigin()->getInput()->decoratedPath();
      break;
    }
    } // end of the big switch (action)
  } while (Cycle);
  return true;
}
