#"===------------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
#"===------------------------------------------------------------------------===

ARCH = {
  "mach": "EM_ARM",
  "endianness": "little",
  "bits": 32,
  "instr_bytes": 4,
  "config": {
    "scratch_reg": "r4",
    "compiler": ["clang", "-target", "armv7a-none-linux-gnueabi"],
    "linker": ["ld.eld", "-m", "armelf_linux_eabi"],
    "readelf": ["llvm-readelf"],
    "objdump": ["llvm-objdump"],
    "run_prefix": ["qemu-arm"],
    "run_timeout_seconds": 5,
    "address_target_templates": {
      "data": "address.s.in",
      "interworking": {
        "template": "address-interworking.s.in",
        "symbols": {
          "arm": "arm_v",
          "thumb": "thumb_v",
        },
        "usages": {
          "arm_usage": {"symbol": "arm_v", "label": "arm"},
          "thumb_usage": {"symbol": "thumb_v", "label": "thumb"},
        },
      },
    },
  },
  "relocs": [
    {
      "name": "R_ARM_ABS32",
      "cases": [
        {
          "name": "default",
          "category": "address",
          "usage": "ldr {{reg}}, ={{var}}",
          "static_template": "address-static.s.in",
          "static_usage": ".word {{var}} + 4",
        },
      ],
    },

    {
      "name": "R_ARM_CALL",
      "cases": [
        {
          "name": "default",
          "category": "branch",
          "static_only": True,
          "static_template": "branch-static.s.in",
          "static_usage": "bl target_func",
          "disassembly": r"bl\s+\S+\s+<target_func>(?:\s|$)",
        },
      ],
    },
    # Force TARGET1 onto a literal with .reloc; the assembler does not emit it
    # directly. ELD normalizes TARGET1 to ABS32, so the literal holds v's
    # absolute address. The branch skips the literal before it is dereferenced.
    {
      "name": "R_ARM_TARGET1",
      "cases": [
        {
          "name": "default",
          "category": "address",
          "usage": "ldr {{reg}}, .L{{label}}_target1\n"
                   "  b .L{{label}}_after_target1\n"
                   ".L{{label}}_target1:\n"
                   "  .reloc ., R_ARM_TARGET1, {{var}}\n"
                   "  .word 0\n"
                   ".L{{label}}_after_target1:",
        },
      ],
    },
    # The literal receives S-P. With this layout, ARM's PC at the add
    # instruction equals the relocation place P, so adding the literal
    # reconstructs v's address. The branch skips the embedded literal.
    {
      "name": "R_ARM_REL32",
      "cases": [
        {
          "name": "default",
          "category": "address",
          "usage": "ldr {{reg}}, .L{{label}}_rel32\n"
                   "  add {{reg}}, pc, {{reg}}\n"
                   "  b .L{{label}}_after_rel32\n"
                   ".L{{label}}_rel32:\n"
                   "  .reloc ., R_ARM_REL32, {{var}}\n"
                   "  .word 0\n"
                   ".L{{label}}_after_rel32:",
        },
      ],
    },
    # PREL31 stores a signed 31-bit S-P difference. Keep the negative and
    # positive displacement checks as separate runtime cases.
    {
      "name": "R_ARM_PREL31",
      "cases": [
        {
          "name": "backward",
          "category": "address",
          "address_targets": ["data"],
          "usage": "b .L{{label}}_prel31_start\n"
                   ".L{{label}}_prel31_backward_target:\n"
                   "  .word 42\n"
                   ".L{{label}}_prel31_start:\n"
                   "  ldr {{reg}}, .L{{label}}_prel31_backward\n"
                   "  lsl {{reg}}, {{reg}}, #1\n"
                   "  asr {{reg}}, {{reg}}, #1\n"
                   "  add {{reg}}, pc, {{reg}}\n"
                   "  b .L{{label}}_after_prel31_backward\n"
                   ".L{{label}}_prel31_backward:\n"
                   "  .reloc ., R_ARM_PREL31, "
                   ".L{{label}}_prel31_backward_target\n"
                   "  .word 0\n"
                   ".L{{label}}_after_prel31_backward:",
        },
        {
          "name": "forward",
          "category": "address",
          "usage": "ldr {{reg}}, .L{{label}}_prel31_forward\n"
                   "  lsl {{reg}}, {{reg}}, #1\n"
                   "  asr {{reg}}, {{reg}}, #1\n"
                   "  add {{reg}}, pc, {{reg}}\n"
                   "  b .L{{label}}_after_prel31_forward\n"
                   ".L{{label}}_prel31_forward:\n"
                   "  .reloc ., R_ARM_PREL31, {{var}}\n"
                   "  .word 0\n"
                   ".L{{label}}_after_prel31_forward:",
        },
      ],
    },
  ],
}
