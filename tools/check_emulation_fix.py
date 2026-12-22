#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build and test a candidate, reproduce a failure and protect a working game."""

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import compatibility
import run_title


def validate_plan(rows: list[compatibility.Row], target: str, control: str) -> None:
    by_name = {row["name"]: row for row in rows}
    if target not in by_name or control not in by_name or target == control:
        raise ValueError("name a target and a separate control from the plan")
    for row in rows:
        if not row["checkpoints"] or row["performance"]:
            raise ValueError(f"{row['name']}: use functional scenarios with explicit checkpoints")
    images = [Path(by_name[name]["argv"][0]) for name in (target, control)]
    target_id, control_id = [run_title.read_xbe_info(path)["title_id"] for path in images]
    if not control_id or target_id == control_id:
        raise ValueError("the control must have a distinct, nonzero Xbox title ID")


def build_and_test(build: Path, tests: list[str], folder: Path) -> int:
    if not all(re.fullmatch(r"host-[a-zA-Z0-9_-]+", name) for name in tests):
        raise ValueError("specify exact Meson host test names")
    logbase = folder.name
    with (folder / "meson.log").open("w", encoding="utf-8") as log:
        for command in (
            ["meson", "compile", "-C", str(build)],
            ["meson", "test", "-C", str(build), "--no-rebuild", "--logbase", logbase, *tests],
        ):
            result = subprocess.run(
                command,
                stdout=log,
                stderr=subprocess.STDOUT,
                timeout=1200,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            if result.returncode:
                print(f"Meson {command[1]} failed. See {log.name}", file=sys.stderr)
                return 1 if command[1] == "test" else 2
    # Meson can exit successfully with skipped tests or an empty selection.
    results = build / "meson-logs" / f"{logbase}.json"
    passed = set()
    with results.open(encoding="utf-8") as lines:
        for line in lines:
            row = json.loads(line)
            if row["result"] == "OK":
                passed.add(row["name"].split(":")[-1])
    missing = set(tests) - passed
    if missing:
        raise ValueError(f"no passing Meson result for {sorted(missing)}")
    print("Passed", ", ".join(tests))
    return 0


def check(args: argparse.Namespace) -> int:
    rows = compatibility.scenarios(args.plan.resolve())
    validate_plan(rows, args.target, args.control)
    before = args.before.resolve()
    build = args.build_dir.resolve()
    candidate = build / "src/cxbx/cxbx.exe"
    if not before.is_file() or not before.with_name("Cxbx.dll").is_file():
        raise ValueError("provide a previous launcher with its matching Cxbx.dll")
    if before.parent == candidate.parent:
        raise ValueError("keep the previous build outside the candidate output directory")
    args.out.mkdir(parents=True, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix="fix-", dir=args.out))
    print("Results in", folder, flush=True)
    code = build_and_test(build, args.test, folder)
    if code:
        return code
    if not candidate.is_file() or not candidate.with_name("Cxbx.dll").is_file():
        raise ValueError("candidate build lacks cxbx.exe or Cxbx.dll")
    if run_title.digest(before) == run_title.digest(candidate) and run_title.digest(
        before.with_name("Cxbx.dll")
    ) == run_title.digest(candidate.with_name("Cxbx.dll")):
        raise ValueError("both builds are identical")

    old = folder / "before"
    old.mkdir()
    code = compatibility.execute(rows, old, before, None, None)
    if code != 1:
        raise ValueError("baseline must reproduce the target failure")
    # The batch runner validates every prior status before launching any candidate.
    new = folder / "after"
    new.mkdir()
    return compatibility.execute(rows, new, candidate, old / "batch.json", None, args.target)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    parser.add_argument("--before", required=True, type=Path, help="previous cxbx.exe")
    parser.add_argument("--build-dir", required=True, type=Path, help="candidate Meson directory")
    parser.add_argument("--test", action="append", required=True, help="host test (repeatable)")
    parser.add_argument("--target", required=True, help="scenario that must recover")
    parser.add_argument("--control", required=True, help="known-good scene from another game")
    parser.add_argument("--out", type=Path, default=Path(__file__).parent / "run")
    try:
        return check(parser.parse_args())
    except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
        print(f"check_emulation_fix: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
