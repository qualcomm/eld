//===- AArch64RelocationHelpers.h------------------------------------------===//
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

//===- AArch64RelocationHelpers.h -----------------------------------------===//
//===----------------------------------------------------------------------===//
#ifndef TARGET_AARCH64_AARCH64RELOCATIONHELPERS_H
#define TARGET_AARCH64_AARCH64RELOCATIONHELPERS_H

#include "AArch64Relocator.h"
#include "eld/Readers/ELFSection.h"
#include "eld/Support/MsgHandling.h"

namespace eld {
//===----------------------------------------------------------------------===//
// Relocation helper functions
//===----------------------------------------------------------------------===//
// Return true if overflow
static inline bool helper_check_signed_overflow(Relocator::DWord Value,
                                                unsigned Bits) {
  if (Bits >= sizeof(int64_t) * 8)
    return false;
  int64_t signed_val = static_cast<int64_t>(Value);
  int64_t max = (1L << (Bits - 1)) - 1;
  int64_t min = -(1L << (Bits - 1));
  if (signed_val > max || signed_val < min)
    return true;
  return false;
}

static inline Relocator::Address
helper_get_page_address(Relocator::Address Value) {
  return (Value & ~(Relocator::Address)0xFFF);
}

static inline Relocator::Address
helper_get_page_offset(Relocator::Address Value) {
  return (Value & (Relocator::Address)0xFFF);
}

static inline uint32_t get_mask(uint32_t Value) {
  if (Value == 32)
    return 0xffffffff;
  return (((uint32_t)1U << (Value)) - 1);
}

static inline uint32_t helper_reencode_adr_imm(uint32_t Inst, uint32_t Imm) {
  return (Inst & ~((get_mask(2) << 29) | (get_mask(19) << 5))) |
         ((Imm & get_mask(2)) << 29) | ((Imm & (get_mask(19) << 2)) << 3);
}

// Re-encode the imm field of add immediate.
static inline uint32_t helper_reencode_add_imm(uint32_t Inst, uint32_t Imm) {
  return (Inst & ~(get_mask(12) << 10)) | ((Imm & get_mask(12)) << 10);
}

// Encode the 26-bit offset of unconditional branch.
static inline uint32_t helper_reencode_branch_offset_26(uint32_t Inst,
                                                        uint32_t Off) {
  return (Inst & ~get_mask(26)) | (Off & get_mask(26));
}

// Encode the 19-bit offset of conditional branch and compare & branch.
static inline uint32_t helper_reencode_cond_branch_ofs_19(uint32_t Inst,
                                                          uint32_t Off) {
  return (Inst & ~(get_mask(19) << 5)) | ((Off & get_mask(19)) << 5);
}

// Encode the imm field of tbz/tbnz
static inline uint32_t helper_reencode_tbz_imm_14(uint32_t Inst, uint32_t Imm) {
  return (Inst & ~(get_mask(14) << 5)) | ((Imm & get_mask(14)) << 5);
}

// Re-encode the imm field of ld/st pos immediate.
static inline uint32_t helper_reencode_ldst_pos_imm(uint32_t Inst,
                                                    uint32_t Imm) {
  return (Inst & ~(get_mask(12) << 10)) | ((Imm & get_mask(12)) << 10);
}

// Encode the literal field ([23:5] of ldr.
static inline uint32_t helper_reencode_ld_literal_19(uint32_t Inst,
                                                     uint32_t Imm) {
  return (Inst & ~(get_mask(19) << 5)) | ((Imm & get_mask(19)) << 5);
}

// Re-encode the imm field of movz/movk
static inline uint32_t helper_reencode_movzk_imm(uint32_t Inst, uint32_t Imm) {
  return (Inst & ~(get_mask(16) << 5)) | ((Imm & get_mask(16)) << 5);
}

static inline uint32_t helper_get_upper32(Relocator::DWord Data) {
  return Data >> 32;
}

static inline void helper_put_upper32(uint32_t Data, Relocator::DWord &Des) {
  *(reinterpret_cast<uint32_t *>(&Des)) = Data;
}
} // namespace eld
#endif
