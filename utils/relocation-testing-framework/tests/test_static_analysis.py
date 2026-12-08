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


if __name__ == "__main__":
    unittest.main()
