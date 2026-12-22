#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the current checkout and run host and optional guest regression checks."""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import check_emulation_fix
import compatibility

DEFAULT_TESTS = ["host-input-translation", "host-nv2a-pgraph-transform-state"]


def classify(batch: compatibility.Row) -> int:
    """Only repeatable failures with comparable inputs should mark a revision bad."""
    verdicts: dict[str, set[str]] = {}
    for attempt in batch["attempts"]:
        status = attempt["status"]
        comparison = attempt.get("comparison", {})
        if status not in {"pass", "fail", "different"} or comparison.get("verdict") not in {
            "match",
            "different",
        }:
            return 2
        verdicts.setdefault(attempt["name"], set()).add(status)
    if not verdicts or any(len(statuses) != 1 for statuses in verdicts.values()):
        return 2
    return int(any(statuses != {"pass"} for statuses in verdicts.values()))


def check(args: argparse.Namespace) -> int:
    build = args.build_dir.resolve()
    metadata = json.loads((build / "meson-info/meson-info.json").read_bytes())
    if not Path(metadata["directories"]["source"]).samefile(Path.cwd()):
        raise ValueError("Meson build belongs to another checkout")
    if args.pre_commit and subprocess.run(["git", "diff", "--quiet", "--"], timeout=30).returncode:
        raise ValueError("unstaged tracked edits would change the build being checked")
    if bool(args.plan) != bool(args.baseline):
        raise ValueError("provide a plan and its reviewed batch.json together")
    rows = []
    if args.plan:
        rows = compatibility.scenarios(args.plan.resolve())
        compatibility.baseline_paths(rows, args.baseline, None)
        # A bisect search can use a fixed runner from another worktree.
        for row in rows:
            row["argv"].extend(["--source-root", str(Path.cwd())])
    folder = Path(tempfile.mkdtemp(prefix="gate-", dir=build))
    print(f"Regression results in {folder}", flush=True)
    head = subprocess.run(
        ["git", "rev-parse", "--verify", "HEAD"], capture_output=True, text=True, timeout=30
    )
    if head.returncode == 0:
        (folder / "revision.txt").write_text(head.stdout, encoding="utf-8")
    tests = args.test or DEFAULT_TESTS
    code = check_emulation_fix.build_and_test(build, tests, folder)
    if code == 1 and args.bisect:
        # A nonzero Meson exit alone can be a runner or configuration error.
        log = build / "meson-logs" / f"{folder.name}.json"
        with log.open(encoding="utf-8") as results:
            if not any(
                row["result"] == "FAIL" and row["name"].split(":")[-1] in tests
                for row in map(json.loads, results)
            ):
                return 2
    if code or not rows:
        return code
    exe = build / "src/cxbx/cxbx.exe"
    if not exe.is_file() or not exe.with_name("Cxbx.dll").is_file():
        raise ValueError("candidate build lacks cxbx.exe or Cxbx.dll")
    code = compatibility.execute(rows, folder, exe, args.baseline, None, dashboard=True)
    if args.bisect:
        return classify(json.loads((folder / "batch.json").read_bytes()))
    return code


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--bisect", action="store_true", help="skip inconclusive revisions with 125")
    mode.add_argument("--pre-commit", action="store_true")
    parser.add_argument("--build-dir", type=Path, default=os.getenv("CXBX_GATE_BUILD", "build-min"))
    parser.add_argument("--test", action="append", help="exact Meson host test name, repeatable")
    parser.add_argument("--plan", type=Path, default=os.getenv("CXBX_GATE_PLAN"))
    parser.add_argument("--baseline", type=Path, default=os.getenv("CXBX_GATE_BASELINE"))
    args = parser.parse_args(argv)
    try:
        code = check(args)
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        subprocess.SubprocessError,
        SystemExit,
    ) as exc:
        print(f"regression_gate: {exc}", file=sys.stderr)
        code = 2
    return 125 if args.bisect and code == 2 else code


if __name__ == "__main__":
    sys.exit(main())
