# ===----------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===----------------------------------------------------------------------===
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess


DIAGNOSTIC = re.compile(
    r"^(.+?):(\d+):(\d+): (warning|error|fatal error): (.+?)"
    r"(?: \[([\w-]+)(?:,[^\]]+)?\])?$"
)


def git_diff(revision, *args):
    return subprocess.check_output(
        ["git", "--literal-pathspecs", "diff", "--no-ext-diff", "--no-textconv",
         revision, *args],
        text=True,
    )


def changed_lines(revision):
    changes = iter(git_diff(revision, "--name-status", "-z", "--find-renames",
                            "--diff-filter=ACMRT").split("\0")[:-1])
    for status in changes:
        old_name = name = next(changes)
        if status.startswith(("R", "C")):
            name = next(changes)
        if not name.startswith(("include/eld/", "lib/")):
            continue
        if name.startswith(("include/eld/PluginAPI/", "lib/LinkerWrapper/")):
            continue
        path = Path(name)
        if path.suffix not in {".h", ".hpp", ".hh", ".hxx", ".cpp", ".cc", ".cxx"}:
            continue
        patch = git_diff(revision, "--find-renames", "--unified=0", "--no-color",
                         "--", old_name, name)
        ranges = []
        for start, count in re.findall(
            r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@", patch, re.M
        ):
            start, count = int(start), int(count or "1")
            if count:
                ranges.append([start, start + count - 1])
        if ranges:
            yield path, ranges


def escape_command(value):
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def report_diagnostics(output, path, ranges, annotations):
    if "[clang-tidy-config]" in output:
        print(output, end="")
        return True
    failed = False
    for diagnostic in output.splitlines():
        match = DIAGNOSTIC.fullmatch(diagnostic)
        if not match:
            if diagnostic.startswith(("Error ", "error:", "LLVM ERROR:")):
                print(diagnostic)
            continue
        location, line, column, severity, message, check = match.groups()
        if severity != "warning":
            print(diagnostic)
            failed = True
            continue
        if not check or Path(location).resolve() != path.resolve() or not any(
            start <= int(line) <= end for start, end in ranges
        ):
            continue
        print(diagnostic)
        failed = True
        if annotations:
            filename = escape_command(path.as_posix()).replace(":", "%3A").replace(",", "%2C")
            text = escape_command(f"{message} [{check}]")
            print(f"::warning file={filename},line={line},col={column}::{text}")
    return failed


def clang_tidy_command(executable, config, require_custom_checks):
    full_command = [
        executable,
        "--experimental-custom-checks",
        f"--config-file={config}",
    ]
    help_result = subprocess.run(
        [executable, "--help-hidden"], capture_output=True, text=True, check=True
    )
    if "--experimental-custom-checks" in help_result.stdout:
        return full_command
    if require_custom_checks:
        raise ValueError(f"{executable}: custom ELD checks are unavailable")

    print(
        f"{executable}: running only built-in checks; custom ELD checks are unavailable.",
        flush=True,
    )
    builtin_config = config.read_text(encoding="utf-8").split("\nCustomChecks:", 1)[0]
    builtin_config = re.sub(
        r"^  custom-eld-[\w-]+,?$\n?", "", builtin_config, flags=re.M
    )
    return [executable, f"--config={builtin_config}"]


def main():
    parser = argparse.ArgumentParser(description="Check ELD conventions on added lines.")
    parser.add_argument("revision", help="git diff revision or range")
    parser.add_argument(
        "build_dir", type=Path, nargs="?",
        help="directory containing compile_commands.json"
    )
    parser.add_argument("--clang-tidy", help="override the clang-tidy executable")
    parser.add_argument("--target", help="override the compiler target triple")
    parser.add_argument("--annotations", action="store_true", help="emit GitHub warnings")
    parser.add_argument("--require-custom-checks", action="store_true")
    parser.add_argument("--list-files", action="store_true",
                        help="list eligible changed files without running clang-tidy")
    args = parser.parse_args()

    files = list(changed_lines(args.revision))
    if args.list_files:
        for path, _ in files:
            print(path)
        return 0

    if not args.build_dir or not (args.build_dir / "compile_commands.json").is_file():
        parser.error(f"no compile_commands.json in {args.build_dir}")
    requested_tool = args.clang_tidy or "clang-tidy"
    executable = shutil.which(requested_tool)
    if not executable:
        parser.error(f"{requested_tool} not found on PATH")
    config = Path(__file__).with_name("eld-conventions.clang-tidy").resolve()
    try:
        command = clang_tidy_command(executable, config, args.require_custom_checks)
    except (OSError, subprocess.CalledProcessError, ValueError) as error:
        parser.error(f"cannot query {executable}: {error}")
    if args.target:
        command.append(f"--extra-arg=--target={args.target}")
    status = 0
    for path, ranges in files:
        print(f"Checking {path}", flush=True)
        line_filter = json.dumps([{"name": path.as_posix(), "lines": ranges}])
        result = subprocess.run(
            [
                *command,
                "--warnings-as-errors=-*",
                "--use-color=false",
                f"--line-filter={line_filter}",
                "-p",
                str(args.build_dir),
                str(path),
            ],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )
        if report_diagnostics(result.stdout, path, ranges, args.annotations):
            status = 1
        if result.returncode:
            print(f"clang-tidy failed for {path} (exit {result.returncode})", flush=True)
            status = 1
    return status


if __name__ == "__main__":
    raise SystemExit(main())
