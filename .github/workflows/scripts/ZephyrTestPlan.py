"""Convert the checked-in Zephyr scenario list into a Twister test plan."""
# ===----------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===----------------------------------------------------------------------===

import argparse
import json
import os
import sys
from pathlib import Path

import yaml


def discover_scenarios(test_root):
    scenarios = set()
    for directory, _, filenames in os.walk(test_root):
        for filename in ("testcase.yaml", "tests.yaml", "sample.yaml"):
            if filename in filenames:
                definition = Path(directory) / filename
                with definition.open(encoding="utf-8") as stream:
                    data = yaml.safe_load(stream) or {}
                scenarios.update(data.get("tests", {}))
                break
    return scenarios


def warn(message):
    if os.environ.get("GITHUB_ACTIONS") == "true":
        escaped = message.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        print(f"::warning::{escaped}")
    else:
        print(f"warning: {message}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("test_list", type=Path)
    parser.add_argument("board")
    parser.add_argument("output", type=Path)
    parser.add_argument("--zephyr-base", type=Path, required=True)
    args = parser.parse_args()

    test_root = args.zephyr_base / "tests"
    if not test_root.is_dir():
        parser.error(f"Zephyr test tree not found: {test_root}")
    available = discover_scenarios(test_root)

    suites = []
    seen = set()
    for number, line in enumerate(args.test_list.read_text(encoding="utf-8").splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 4 or not all(fields) or fields[0] not in ("core", "integration"):
            parser.error(f"{args.test_list}:{number}: expected group, platform, toolchain, scenario")
        _, platform, toolchain, name = fields
        if platform.split("/", 1)[0] != args.board:
            continue
        key = (platform, toolchain, name)
        if key in seen:
            parser.error(f"{args.test_list}:{number}: duplicate configuration: {key}")
        seen.add(key)
        if name not in available:
            warn(f"{args.test_list}:{number}: Zephyr scenario {name!r} not found; skipping {platform} ({toolchain})")
            continue
        suites.append({"name": name, "platform": platform, "toolchain": toolchain})

    if not suites:
        parser.error(f"{args.test_list}: no remaining scenarios for {args.board}")
    args.output.write_text(json.dumps({"testsuites": suites}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
