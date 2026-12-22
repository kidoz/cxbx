#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Repeat the shared probe and live audio plans in order without dropping failures."""

import argparse
import json
import sys
from pathlib import Path

import compat_dashboard
import compatibility
import nightly_regression
import run_title

sys.path.insert(0, str(Path(__file__).resolve().parent / "xtest"))
import xtest


def audit(
    folder: Path, batch: compatibility.Row, rows: list[compatibility.Row], identity: dict[str, str]
) -> int:
    """Make sure passing probes kept the same binaries and full reference verdicts."""
    attempts = batch["attempts"]
    if [a["name"] for a in attempts] != [row["name"] for row in rows]:
        raise ValueError("missing or reordered stability results")
    changed = False
    for row, attempt in zip(rows, attempts, strict=True):
        if attempt["status"] != "pass":
            continue
        path = folder / attempt["summary"]
        provenance = json.loads(path.read_bytes())["provenance"]
        xbe = Path(row["argv"][0])
        probe, suite = xbe.parents[1].name, xbe.parents[3]
        if any(provenance.get(k) != identity[k] for k in ("exe", "dll")) or (
            provenance.get("xbe") != identity[str(xbe)]
        ):
            attempt.update(status="inconclusive", issue_kind="Build or probe changed during run")
        else:
            expected = (suite / "golden/cxbx" / f"{probe}.golden").read_text(encoding="utf-8")
            trace = xtest.dbgprint_trace(path.with_name("run.log"))
            values = xtest.probe_golden_mode(suite, probe) == "values"
            if xtest.normalize_for_golden(trace, values) == expected.splitlines():
                continue
            attempt.update(status="fail", issue_kind="Probe trace differs from golden file")
        changed = True
    if changed:
        batch["scenarios"] = compatibility.aggregate(attempts)
        (folder / "batch.json").write_text(json.dumps(batch, indent=2) + "\n", encoding="utf-8")
        compat_dashboard.write(folder, batch)
    statuses = {a["status"] for a in attempts}
    if statuses & {"fail", "different"}:
        return 1
    return 0 if statuses == {"pass"} else 2


def run(exe: Path, out: Path, rounds: int) -> int:
    if not 2 <= rounds <= 100:
        raise ValueError("use 2 to 100 rounds")
    if not exe.is_file() or not exe.with_name("Cxbx.dll").is_file():
        raise ValueError("provide a built launcher with its matching DLL")
    rows = compatibility.scenarios(nightly_regression.SHARED)
    rows.extend(compatibility.scenarios(nightly_regression.AUDIO))
    identity = {"exe": run_title.digest(exe), "dll": run_title.digest(exe.with_name("Cxbx.dll"))}
    for row in rows:
        row["repeat"] = 1
        identity[row["argv"][0]] = run_title.digest(Path(row["argv"][0]))
    out.mkdir(parents=True)
    print(out, flush=True)
    reference = None
    codes = []
    summary = out / "stability.md"
    summary.write_text(
        "# Stability checks\n\n| Round | Passed | Notes |\n|---|---|---|\n",
        encoding="utf-8",
    )
    for number in range(1, rounds + 1):
        folder = out / f"round-{number:02d}"
        folder.mkdir()
        compatibility.execute(rows, folder, exe, reference, None, dashboard=True)
        path = folder / "batch.json"
        batch = json.loads(path.read_bytes())
        code = audit(folder, batch, rows, identity)
        codes.append(code)
        attempts = batch["attempts"]
        issues = [
            f"{a['name']} ({a.get('issue_kind', a['status'])})"
            for a in attempts
            if a["status"] != "pass"
        ]
        passed = len(attempts) - len(issues)
        if reference is None and not code:
            reference = path
            issues.append("Reference for later rounds")
        with summary.open("a", encoding="utf-8") as report:
            report.write(
                f"| [{number}]({folder.name}/dashboard.html) | "
                f"{passed}/{len(rows)} | {', '.join(issues) or 'None'} |\n"
            )
        print(f"Round {number}/{rounds} ended with code {code}", flush=True)
    return 1 if 1 in codes else max(codes)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--rounds", type=int, default=10)
    args = parser.parse_args()
    try:
        return run(args.exe.resolve(), args.out, args.rounds)
    except (OSError, ValueError, KeyError) as error:
        print(f"stability: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
