# ===----------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===----------------------------------------------------------------------===
from contextlib import chdir, redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from check_eld_conventions import __file__ as linter_script
from check_eld_conventions import changed_lines, report_diagnostics


class ChangedLinesTest(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(TemporaryDirectory())
        self.enterContext(chdir(directory))
        self.git("init", "-q")
        self.git("config", "user.email", "test@example.com")
        self.git("config", "user.name", "Convention tests")
        Path("lib").mkdir()

    def git(self, *args):
        return subprocess.check_output(["git", *args], text=True).strip()

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "fixture")
        return self.git("rev-parse", "HEAD")

    def test_pr_range_uses_merge_base(self):
        source = Path("lib/Layout.cpp")
        source.write_text("first\nsecond\nthird\nlast\n")
        ancestor = self.commit()
        source.write_text("base branch only\nsecond\nthird\nlast\n")
        base = self.commit()
        self.git("checkout", "--detach", ancestor)
        source.write_text("first\nreplacement\nthird\nlast\nnew\n")
        self.commit()
        self.assertEqual(list(changed_lines(f"{base}...HEAD")),
                         [(source, [[2, 2], [5, 5]])])

    def test_rename_checks_only_edited_lines(self):
        source = Path("lib/Old.cpp")
        renamed = Path("lib/New[1].cpp")
        text = "first line\nsecond line\nthird line\nfourth line\n"
        source.write_text(text)
        base = self.commit()
        source.rename(renamed)
        self.commit()
        self.assertEqual(list(changed_lines(f"{base}...HEAD")), [])
        renamed.write_text(text.replace("second line", "replaced line"))
        self.commit()
        self.assertEqual(list(changed_lines(f"{base}...HEAD")),
                         [(renamed, [[2, 2]])])

    def test_deletion_only_skips_file(self):
        source = Path("lib/Layout.cpp")
        source.write_text("first\nsecond\n")
        self.commit()
        source.write_text("first\n")
        self.assertEqual(list(changed_lines("HEAD")), [])

    @unittest.skipUnless(os.environ.get("ELD_TEST_CLANG_TIDY"), "needs clang-tidy")
    def test_clang_tidy_uses_changed_lines_in_relative_paths(self):
        source = Path("lib/Layout.cpp")
        source.write_text("#ifndef __aarch64__\n#error Wrong target\n#endif\n"
                          "int resolveSymbol(int oldName) { return oldName; }\n")
        self.commit()
        Path("compile_commands.json").write_text(json.dumps([{
            "directory": str(Path.cwd()),
            "arguments": ["clang++", "-c", str(source)],
            "file": str(source),
        }]))
        command = [sys.executable, linter_script, "HEAD", ".", "--clang-tidy",
                   os.environ["ELD_TEST_CLANG_TIDY"], "--require-custom-checks",
                   "--target", "aarch64-unknown-linux-gnu"]
        with source.open("a") as output:
            output.write("int getSize(int Size) { return Size; }\n")
        clean = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(clean.returncode, 0, clean.stdout + clean.stderr)
        with source.open("a") as output:
            output.write("bool isAllowed(bool BAllow) { return BAllow; }\n"
                         "int getOffset(int badOffset) { return badOffset; }\n")
        findings = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(findings.returncode, 1, findings.stdout + findings.stderr)
        self.assertIn("custom-eld-legacy-bool-prefix", findings.stdout)
        self.assertIn("badOffset", findings.stdout)
        self.assertNotIn("oldName", findings.stdout)


class DiagnosticTest(unittest.TestCase):
    def test_primary_must_be_on_an_added_line(self):
        source = Path("lib/Layout.cpp")
        legacy = (
            f"{source.resolve()}:9:2: warning: legacy [readability-test]\n"
            f"{source.resolve()}:10:3: note: related note on an added line\n"
            f"{source.resolve().with_name('Other.cpp')}:10:3: warning: "
            "other file [readability-test]\n"
        )
        with redirect_stdout(StringIO()) as log:
            self.assertFalse(report_diagnostics(legacy, source, [[10, 10]], True))
        self.assertEqual(log.getvalue(), "")
        added = f"{source.resolve()}:10:3: warning: added [readability-test]\n"
        with redirect_stdout(StringIO()) as log:
            self.assertTrue(report_diagnostics(legacy + added, source, [[10, 10]], True))
        self.assertIn("::warning file=lib/Layout.cpp,line=10,col=3::added", log.getvalue())
        self.assertNotIn("legacy", log.getvalue())

    def test_compiler_error_is_not_hidden(self):
        source = Path("lib/Layout.cpp")
        error = f"{source.resolve()}:9:2: error: compile failure [clang-diagnostic-error]"
        with redirect_stdout(StringIO()) as log:
            self.assertTrue(report_diagnostics(error, source, [[10, 10]], True))
        self.assertIn(error, log.getvalue())


if __name__ == "__main__":
    unittest.main()
