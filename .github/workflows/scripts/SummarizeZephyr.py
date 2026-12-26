"""Summarize final Twister results from the ELD Zephyr board matrix."""
# ===----------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===----------------------------------------------------------------------===

import argparse
import json
import os
from collections import Counter
from pathlib import Path


OUTCOMES = {
    "passed": "Passed",
    "failed": "Failed",
    "error": "Errors",
    "not run": "Build-only",
    "skipped": "Skipped",
    "quarantined": "Quarantined",
    "other": "Other",
}
COLUMNS = {"reported": "Reported", "ran": "Ran", **OUTCOMES}


def count_planned(plan, board):
    try:
        return sum(
            suite["status"] in (None, "None")
            and suite["platform"].split("/", 1)[0] == board
            for suite in plan["testsuites"]
        )
    except (AttributeError, KeyError, TypeError):
        return None


def count_results(report, board):
    counts = Counter()
    for suite in report["testsuites"]:
        if suite["platform"].split("/", 1)[0] != board:
            continue
        status = suite.get("status")
        if status == "filtered":
            continue
        if status == "skipped" and (suite.get("reason") or "").startswith("Quarantine:"):
            status = "quarantined"
        counts["reported"] += 1
        if float(suite.get("execution_time") or 0) > 0:
            counts["ran"] += 1
        counts[status if status in OUTCOMES else "other"] += 1
    return counts


def read_report(path):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def report_platforms(report):
    try:
        return report["environment"]["options"]["platform"]
    except (KeyError, TypeError):
        return []


def read_board_report(results, artifact, filename, board):
    report = read_report(results / artifact / filename)
    if report is None:
        single_report = read_report(results / filename)
        if report_platforms(single_report) == [board]:
            return single_report
    return report


def print_row(board, planned, counts, note=""):
    planned_value = "—" if planned is None else f"{planned:,}"
    values = ["—" if counts is None else f"{counts[key]:,}" for key in COLUMNS]
    print("| " + " | ".join([board, planned_value, *values, note]) + " |")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    args = parser.parse_args()
    targets = json.loads(os.environ["TARGETS"])
    prefix = os.environ["ARTIFACT_PREFIX"]

    pr_run = os.environ.get("PR_RUN") == "true"

    print("## Zephyr Twister results\n")
    print(f"Zephyr revision: `{os.environ['ZEPHYR_REVISION']}`\n")
    print("| Board | Planned | " + " | ".join(COLUMNS.values()) + " | Report |")
    print("| :-- | --: | " + " --: |" * len(COLUMNS) + " :-- |")

    totals = Counter()
    planned_total = 0
    plans_available = 0
    available = 0
    expected = len(targets)
    for target in targets:
        board = target["board"]
        if pr_run and board == "qemu_riscv32_xip":
            expected -= 1
            print_row(f"`{board}`", None, None, "Smoke test only for PRs")
            continue
        plan = read_board_report(args.results, prefix + board, "testplan.json", board)
        report = read_board_report(args.results, prefix + board, "twister.json", board)
        planned = count_planned(plan, board)
        try:
            counts = count_results(report, board)
        except (AttributeError, KeyError, TypeError, ValueError):
            counts = None
        if planned is not None:
            planned_total += planned
            plans_available += 1
        if counts is not None:
            available += 1
            totals.update(counts)
        note = ""
        if planned is None or counts is None:
            note = f"{int(planned is not None)}/1 plans, {int(counts is not None)}/1 results"
        print_row(f"`{board}`", planned, counts, note)

    print_row("**Total**", planned_total if plans_available else None, totals if available else None,
              f"{plans_available}/{expected} plans, {available}/{expected} results")
    if not pr_run:
        print("\n**Nightly test list:** `.github/zephyr/zephyr-nightly-tests.tsv`.")
    print("\nPlanned counts the configurations Twister selected before execution, including build-only "
          "configurations but not pre-skipped or quarantined configurations. A dash means data is unavailable. "
          "Outcome counts are final Twister scenario/board results, not individual test cases or retry attempts. "
          "Ran counts reports with nonzero execution time and overlaps the outcome columns. "
          "Quarantined configurations are counted separately from other skips. Filtered configurations, "
          "and `hello_world` smoke tests are excluded.")


if __name__ == "__main__":
    main()
