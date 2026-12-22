#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reproduce a regression and bisect trusted revisions in a detached worktree."""

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import regression_gate
from compatibility import Row


def git(repo: Path, *args: str) -> str:
    return subprocess.check_output(
        ["git", *args],
        cwd=repo,
        timeout=120,
        encoding="utf-8",
        errors="replace",
        env={**os.environ, "LC_ALL": "C"},
    ).strip()


def failure(folder: Path) -> list[Row]:
    """Record the same failing tests or guest observations across repeated runs."""
    batch = folder / "batch.json"
    if batch.exists():
        attempts = json.loads(batch.read_bytes())["attempts"]
        return [
            {
                "scenario": a["name"],
                "attempt": a["attempt"],
                "outcome": a["outcome"],
                "changes": sorted(a["comparison"].get("changes", {})),
                "frame": a["comparison"].get("first_frame"),
            }
            for a in attempts
            if a["status"] != "pass"
        ]
    results = folder.parent / "meson-logs" / f"{folder.name}.json"
    tests = set(json.loads((folder / "tests.json").read_bytes()))
    failed = []
    for line in results.read_bytes().splitlines():
        row = json.loads(line)
        test = row["name"].split(":")[-1]
        if test in tests:
            tests.remove(test)
            if row["result"] == "FAIL":
                failed.append(test)
            elif row["result"] != "OK":
                return []
    return [] if tests else [{"test": name} for name in sorted(failed)]


def reproduce(
    tree: Path, out: Path, revision: str, flags: list[str], report: Row
) -> list[Row] | None:
    """Return [] for two passes, matching evidence for two failures, or None to skip."""
    build = out / f"build-{revision[:12]}"
    entry: Row = {"revision": revision, "trials": [], "status": "skip"}
    report["revisions"].append(entry)
    log = out / f"{revision}.log"
    print(f"Checking {revision} in {build}", flush=True)
    with log.open("w", encoding="utf-8") as stream:

        def run(command: list[str]) -> int:
            return subprocess.run(
                command,
                cwd=tree,
                stdout=stream,
                stderr=subprocess.STDOUT,
                timeout=2700,
                env={k: v for k, v in os.environ.items() if not k.startswith("CXBX_GATE_")},
            ).returncode

        if run(["meson", "setup", str(build), "--cross-file", "cross/i686-windows-clang.ini"]):
            return None
        first = None
        for _ in range(2):
            before = set(build.glob("gate-*"))
            code = run(
                [
                    sys.executable,
                    str(Path(regression_gate.__file__).resolve()),
                    "--bisect",
                    "--build-dir",
                    str(build),
                    *flags,
                ]
            )
            folders = set(build.glob("gate-*")) - before
            if code not in (0, 1) or len(folders) != 1:
                return None
            folder = folders.pop()
            evidence = failure(folder) if code else []
            entry["trials"].append({"folder": str(folder.relative_to(out)), "failures": evidence})
            if (code and not evidence) or (first is not None and first != evidence):
                return None
            first = evidence
    entry["status"] = "failed" if first else "passed"
    return first


def search(repo: Path, out: Path, good: str, bad: str, flags: list[str]) -> int:
    good, bad = (
        git(repo, "rev-parse", "--verify", "--end-of-options", rev + "^{commit}")
        for rev in (good, bad)
    )
    if good == bad or git(repo, "merge-base", good, bad) != good:
        raise ValueError("good must be an earlier ancestor of bad")
    out.mkdir(parents=True)
    tree = out / "tree"
    report: Row = {"good": good, "bad": bad, "revisions": [], "first_bad": None, "checks": flags}
    path = out / "bisect.json"
    git(repo, "worktree", "add", "--detach", str(tree), good)
    try:
        if reproduce(tree, out, good, flags, report) != []:
            raise ValueError("good endpoint did not pass twice")
        git(tree, "checkout", "--detach", bad)
        target = reproduce(tree, out, bad, flags, report)
        if not target:
            raise ValueError("bad endpoint did not reproduce the same failure twice")
        git(tree, "bisect", "start", bad, good)
        verified = {bad}
        visited = {bad, good}
        while True:
            history = git(tree, "bisect", "log")
            (out / "bisect.log").write_text(history + "\n", encoding="utf-8")
            match = re.search(r"^# first (?:'bad'|bad) commit: \[([0-9a-f]+)\]", history, re.M)
            if match:
                revision = match[1]
                if revision not in verified:
                    raise ValueError("first failing commit was not verified")
                files = git(
                    tree, "diff", "--name-only", "--no-renames", "-z", revision + "^", revision
                )
                report.update(
                    first_bad=revision,
                    failures=target,
                    impact=regression_gate.impact(files.split("\0")),
                )
                print(f"First failing commit {revision}")
                return 0
            revision = git(tree, "rev-parse", "HEAD")
            if revision in visited:
                raise ValueError("ambiguous bisection")
            visited.add(revision)
            observed = reproduce(tree, out, revision, flags, report)
            if observed == target:
                verified.add(revision)
                label = "bad"
            else:
                label = "good" if observed == [] else "skip"
            report["revisions"][-1]["decision"] = label
            try:
                git(tree, "bisect", label)
            except subprocess.CalledProcessError as error:
                # Git exits nonzero when skips leave multiple candidates.
                # Preserve the last decision and candidate list for review.
                report["git_result"] = error.output
                (out / "bisect.log").write_text(git(tree, "bisect", "log") + "\n", encoding="utf-8")
                raise
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report["error"] = str(error)
        raise
    finally:
        try:
            path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            print(path)
        finally:
            # Remove only the worktree we created. Refuse untracked changes.
            git(repo, "worktree", "remove", str(tree))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--good", required=True)
    parser.add_argument("--bad", required=True)
    parser.add_argument("--test", action="append", default=[])
    parser.add_argument("--plan", type=Path)
    parser.add_argument("--baseline", type=Path)
    args = parser.parse_args()
    if bool(args.plan) != bool(args.baseline):
        parser.error("provide both --plan and --baseline")
    flags = [part for test in args.test for part in ("--test", test)]
    if args.plan:
        flags.extend(
            ["--plan", str(args.plan.resolve()), "--baseline", str(args.baseline.resolve())]
        )
    if not flags:
        parser.error("choose a fixed --test or --plan with --baseline")
    try:
        return search(Path.cwd(), args.out.resolve(), args.good, args.bad, flags)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(f"bisect inconclusive: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
