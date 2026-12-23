# ===-----------------------------------------------------------------------
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===-----------------------------------------------------------------------

"""Unit tests for static relocation validation."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


FRAMEWORK_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(FRAMEWORK_DIR))

import framework
import run_analysis
import static_analysis


class DisassemblyTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)

        self.log_dir = Path(directory.name)
        self.executable = self.log_dir / "a.out"
        self.config = {"objdump": ["llvm-objdump"]}
        self.reloc_site = 0x8048058

        self.output = (
            "08048058 <reloc_site>:\n"
            " 8048058: bl 0x8048064 <target_func> @ imm = #0x4\n"
            " 804805c: b 0x804805c\n"
            "08048064 <target_func>:\n"
            " 8048064: bx lr\n"
        )

    def validate(self, pattern, returncode=0):
        result = run_analysis.CommandResult(
            argv=["llvm-objdump"],
            returncode=returncode,
            stdout=self.output,
            stderr="",
        )

        with mock.patch.object(
                run_analysis, "run_command", return_value=result):
            return static_analysis.validate_disassembly(
                self.executable,
                self.reloc_site,
                pattern,
                self.config,
                self.log_dir,
            )

    def test_disassembly_pattern_matches(self):
        self.assertTrue(
            self.validate(
                r"bl\s+\S+\s+<target_func>(?:\s|$)"
            )
        )
        report = (self.log_dir / "report.md").read_text()
        self.assertIn("Result: PASS", report)

    def test_disassembly_pattern_mismatch(self):
        self.assertFalse(self.validate(r"bx\s+lr"))
        report = (self.log_dir / "report.md").read_text()
        self.assertIn("Result: FAIL", report)

    def test_disassembly_pattern_is_optional(self):
        with mock.patch.object(run_analysis, "run_command") as command:
            self.assertTrue(
                static_analysis.validate_disassembly(
                    self.executable,
                    self.reloc_site,
                    None,
                    self.config,
                    self.log_dir,
                )
            )
            command.assert_not_called()

    def test_disassembly_missing_relocation_site(self):
        self.reloc_site = 0x1234

        with self.assertRaisesRegex(
                RuntimeError, "No instruction found at relocation site"):
            self.validate(r"bl\s+.*")

    def test_disassembly_command_failure(self):
        with self.assertRaisesRegex(
                RuntimeError, "llvm-objdump failed"):
            self.validate(r"bl\s+.*", returncode=1)


class StaticOnlyCaseTests(unittest.TestCase):
    def test_static_only_cases_excluded_from_run_matrix(self):
        reloc = {
            "name": "R_ARM_CALL",
            "cases": [
                {
                    "name": "static",
                    "category": "branch",
                    "static_only": True,
                    "static_template": "branch-static.s.in",
                    "static_usage": "bl target_func",
                    "disassembly": r"bl\s+.*",
                },
                {
                    "name": "runtime",
                    "category": "branch",
                    "usage": "bl {{func}}",
                },
            ],
        }

        arch_info = {
            "config": {},
            "relocs": [reloc],
        }

        combinations = list(framework.build_run_matrix(arch_info))

        self.assertEqual(len(combinations), 6)
        self.assertTrue(all(
            combination["relocation"]["case_name"] == "runtime"
            for combination in combinations
        ))

        self.assertEqual(
            run_analysis.check_reloc_description(reloc), ""
        )


class RelocationSiteTests(unittest.TestCase):
    def find_relocation(self, relocations):
        symbols = (
            "  4: 00000004 0 NOTYPE GLOBAL DEFAULT 2 reloc_site\n"
        )

        sections = (
            "  [ 2] .text PROGBITS 00000000 000034 000008 00 AX 0 0 4\n"
            "  [ 3] .rel.text REL 00000000 0000a0 000008 08 I 7 2 4\n"
            "  [ 4] .text.other PROGBITS 00000000 00003c 000008 00 AX 0 0 4\n"
            "  [ 5] .rel.text.other REL 00000000 0000a8 000008 08 I 7 4 4\n"
        )

        with mock.patch.object(
                static_analysis, "run_readelf",
                side_effect=[symbols, sections, relocations]):
            return static_analysis.find_relocation_at_site(
                Path("main.o"),
                "R_ARM_CALL",
                "reloc_site",
                {},
                Path("."),
            )

    def test_relocation_in_wrong_section_is_rejected(self):
        relocations = (
            "Relocation section '.rel.text.other' at offset 0xa8 contains 1 entries:\n"
            "00000004 0000051c R_ARM_CALL 00000000 target_func\n"
        )

        with self.assertRaisesRegex(
                RuntimeError, "R_ARM_CALL not found at reloc_site"):
            self.find_relocation(relocations)

    def test_relocation_in_correct_section_is_selected(self):
        relocations = (
            "Relocation section '.rel.text.other' at offset 0xa8 contains 1 entries:\n"
            "00000004 0000051c R_ARM_CALL 00000000 target_func\n"
            "Relocation section '.rel.text' at offset 0xa0 contains 1 entries:\n"
            "00000004 0000051c R_ARM_CALL 00000000 target_func\n"
        )

        self.assertEqual(self.find_relocation(relocations), 4)

    def test_relocation_at_wrong_offset_is_rejected(self):
        relocations = (
            "Relocation section '.rel.text' at offset 0xa0 contains 1 entries:\n"
            "00000000 0000051c R_ARM_CALL 00000000 target_func\n"
        )

        with self.assertRaisesRegex(
                RuntimeError, "R_ARM_CALL not found at reloc_site"):
            self.find_relocation(relocations)


class StaticDescriptionTests(unittest.TestCase):
    def test_invalid_relocation_descriptions_are_rejected(self):
        for cases in (None, [], [None]):
            with self.subTest(cases=cases):
                arch_info = {
                    "relocs": [{
                        "name": "R_X86_64_PLT32",
                        "cases": cases,
                    }],
                }

                self.assertFalse(
                    static_analysis.run(
                        "x86_64", arch_info, Path(".")
                    )
                )


class StaticRequiredFieldsTests(unittest.TestCase):
    def test_missing_or_invalid_static_fields_are_rejected(self):
        valid_case = {
            "name": "default",
            "category": "branch",
            "static_only": True,
            "static_template": "branch-static.s.in",
            "static_usage": "bl target_func",
            "disassembly": r"bl\s+.*",
        }

        for key in ("disassembly", "static_template", "static_usage"):
            for value in (None, "", " ", 42):
                with self.subTest(key=key, value=value):
                    case = {**valid_case, key: value}
                    arch_info = {
                        "relocs": [{
                            "name": "R_ARM_CALL",
                            "cases": [case],
                        }],
                    }

                    with mock.patch.object(
                            static_analysis,
                            "build_static_case") as validate:
                        self.assertFalse(
                            static_analysis.run(
                                "x86_64", arch_info, Path(".")
                            )
                        )
                        validate.assert_not_called()


class RelocationFieldOffsetTests(unittest.TestCase):
    def find_relocation(self, field_offset):
        symbols = (
            "  4: 0000000000000004 0 NOTYPE GLOBAL DEFAULT 2 reloc_site\n"
        )

        sections = (
            "  [ 2] .text PROGBITS 0000000000000000 000040 000009 00 AX 0 0 4\n"
            "  [ 3] .rela.text RELA 0000000000000000 0000a0 000018 18 I 4 2 8\n"
        )

        relocations = (
            "Relocation section '.rela.text' at offset 0xa0 contains 1 entries:\n"
            "0000000000000005 0000000500000004 R_X86_64_PLT32 0000000000000000 target_func - 4\n"
        )

        with mock.patch.object(
                static_analysis, "run_readelf",
                side_effect=[symbols, sections, relocations]):
            return static_analysis.find_relocation_at_site(
                Path("main.o"),
                "R_X86_64_PLT32",
                "reloc_site",
                {},
                Path("."),
                field_offset,
            )

    def test_relocation_field_offset_is_supported(self):
        self.assertEqual(self.find_relocation(1), 5)

    def test_incorrect_relocation_field_offset_is_rejected(self):
        with self.assertRaisesRegex(
                RuntimeError, "R_X86_64_PLT32 not found at reloc_site"):
            self.find_relocation(0)

    def test_invalid_relocation_field_offset_is_rejected(self):
        for offset in (-1, "1", None, True):
            with self.subTest(offset=offset):
                with self.assertRaisesRegex(
                        ValueError, "must be a non-negative integer"):
                    self.find_relocation(offset)


class StaticBuildReuseTests(unittest.TestCase):
    def test_multiple_checks_reuse_single_build(self):
        case = {
            "name": "default",
            "category": "address",
            "usage": "ldr {{reg}}, ={{var}}",
            "static_template": "address-static.s.in",
            "static_usage": ".word {{var}} + 4",
            "disassembly": r"test pattern",
        }

        reloc = {
            "name": "R_ARM_ABS32",
            "cases": [case],
        }

        config = {
            "compiler": ["clang"],
            "linker": ["ld.eld"],
        }

        arch_info = {
            "config": config,
            "relocs": [reloc],
        }

        with tempfile.TemporaryDirectory() as directory:
            output_dir = Path(directory)
            reloc_dir = output_dir / "static" / "R_ARM_ABS32"
            source = reloc_dir / "main.s"
            obj = reloc_dir / "main.o"
            executable = reloc_dir / "a.out"

            result = run_analysis.CommandResult(
                argv=[],
                returncode=0,
                stdout="",
                stderr="",
            )

            with (
                mock.patch.object(
                    run_analysis, "run_command",
                    return_value=result) as command,
                mock.patch.object(
                    static_analysis, "find_relocation_at_site",
                    return_value=4),
                mock.patch.object(
                    static_analysis, "find_symbol_value",
                    return_value=0x8048078),
                mock.patch.object(
                    static_analysis, "validate_arm_abs32",
                    return_value=True) as value_check,
                mock.patch.object(
                    static_analysis, "validate_disassembly",
                    return_value=True) as disassembly_check,
            ):
                self.assertTrue(
                    static_analysis.run(
                        "arm", arch_info, output_dir
                    )
                )

                self.assertEqual(command.call_args_list, [
                    mock.call(
                        ["clang", "-c", str(source), "-o", str(obj)],
                        reloc_dir,
                    ),
                    mock.call(
                        ["ld.eld", str(obj), "-o", str(executable)],
                        reloc_dir,
                    ),
                ])

                value_check.assert_called_once_with(
                    arch_info, reloc, obj, executable,
                    4, 0x8048078, reloc_dir,
                )

                disassembly_check.assert_called_once_with(
                    executable, 0x8048078, case["disassembly"],
                    config, reloc_dir, "disassembly-report.md",
                )


if __name__ == "__main__":
    unittest.main()
