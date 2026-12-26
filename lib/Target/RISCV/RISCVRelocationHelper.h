//===- RISCVRelocationHelper.h---------------------------------------------===//
// Part of the eld Project, under the BSD License
// See https://github.com/qualcomm/eld/LICENSE.txt for license information.
// SPDX-License-Identifier: BSD-3-Clause
//===----------------------------------------------------------------------===//

#ifndef RISCV_RELOCATION_HELPER_H
#define RISCV_RELOCATION_HELPER_H

namespace {

enum Op {
  // Full instructions.
  NOP = 0x13,

  // U-type opcodes.
  AUIPC = 0x17,
  LUI = 0x37,

  // I-type opcodes.
  ADDI = 0x13,
  JALR = 0x67,
  LD = 0x3003,
  LW = 0x2003,
  SRLI = 0x5013,

  // R-type opcodes.
  SUB = 0x40000033,
};

enum Reg {
  X_ZERO = 0,
  X_RA = 1,
  X_SP = 2,
  X_GP = 3,
  X_TP = 4,
  X_T0 = 5,
  X_T1 = 6,
  X_T2 = 7,
  X_A0 = 10,
  X_T3 = 28
};

[[maybe_unused]] uint32_t hi20(uint32_t Val) { return (Val + 0x800) >> 12; }
[[maybe_unused]] uint32_t lo12(uint32_t Val) { return Val & 4095; }

[[maybe_unused]] uint32_t itype(uint32_t Op, uint32_t Rd, uint32_t Rs1,
                                uint32_t Imm) {
  return Op | (Rd << 7) | (Rs1 << 15) | (Imm << 20);
}
[[maybe_unused]] uint32_t stype(uint32_t Op, uint32_t Rs2, uint32_t Rs1,
                                uint32_t Imm) {
  return Op | ((Imm & 0x1Fu) << 7) | (Rs1 << 15) | (Rs2 << 20) |
         ((Imm >> 5) << 25);
}
[[maybe_unused]] uint32_t rtype(uint32_t Op, uint32_t Rd, uint32_t Rs1,
                                uint32_t Rs2) {
  return Op | (Rd << 7) | (Rs1 << 15) | (Rs2 << 20);
}
[[maybe_unused]] uint32_t utype(uint32_t Op, uint32_t Rd, uint32_t Imm) {
  return Op | (Rd << 7) | (Imm << 12);
}

// QC.EI type instruction
[[maybe_unused]] uint64_t qceitype(uint32_t Xf3, uint32_t Xf2, uint32_t Rd,
                                   uint32_t Rs1, int64_t Imm) {
  uint64_t uimm = (uint64_t)Imm & 0x3FFFFFFu;
  uint64_t inst = 0x1Fu;
  inst |= Rd << 7;
  inst |= Xf3 << 12;
  inst |= Rs1 << 15;
  inst |= (uimm & 0x3FFu) << 20;
  inst |= Xf2 << 30;
  inst |= ((uimm >> 10) & 0xFFFFu) << 32;
  return inst;
}

// QC.ES type instruction
[[maybe_unused]] uint64_t qcestype(uint32_t Xf3, uint32_t Xf2, uint32_t Rs2,
                                   uint32_t Rs1, int64_t Imm) {
  uint64_t uimm = (uint64_t)Imm & 0x3FFFFFFu;
  uint64_t inst = 0x1Fu;
  inst |= (uimm & 0x1Fu) << 7;
  inst |= Xf3 << 12;
  inst |= Rs1 << 15;
  inst |= Rs2 << 20;
  inst |= ((uimm >> 5) & 0x1Fu) << 25;
  inst |= Xf2 << 30;
  inst |= ((uimm >> 10) & 0xFFFFu) << 32;
  return inst;
}

[[maybe_unused]] unsigned getQCEJumpRd(uint64_t Insn) {
  return (Insn >> 15) & 0x3;
}

[[maybe_unused]] bool isValidQCEJumpRd(unsigned Rd) {
  return Rd == X_ZERO || Rd == X_RA;
}

// Extract bits v[begin:end], where range is inclusive, and begin must be < 63.
[[maybe_unused]] uint32_t extractBits(uint64_t V, uint32_t Begin,
                                      uint32_t End) {
  return (V & ((1ULL << (Begin + 1)) - 1)) >> End;
}

[[maybe_unused]] uint32_t setLO12_I(uint32_t Insn, uint32_t Imm) {
  return (Insn & 0xfffff) | (Imm << 20);
}
[[maybe_unused]] uint32_t setLO12_S(uint32_t Insn, uint32_t Imm) {
  return (Insn & 0x1fff07f) | (extractBits(Imm, 11, 5) << 25) |
         (extractBits(Imm, 4, 0) << 7);
}

[[maybe_unused]] unsigned int instruction_length(uint64_t Instr) {
  /* Compressed instruction */
  if ((Instr & 0x3) != 0x3)
    return 2;
  // 32-bit
  if ((Instr & 0x1f) != 0x1f)
    return 4;
  // 48-bit
  if ((Instr & 0x3f) == 0x1f)
    return 6;
  // 64bit
  if ((Instr & 0x7f) == 0x3f)
    return 8;
  return 0;
}

} // namespace

#endif
