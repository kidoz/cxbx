#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare shared probes, check live audio and replay privately reviewed games."""

import argparse
import contextlib
import json
import os
import sys
import tomllib
import traceback
from collections.abc import Callable
from pathlib import Path

import compare_runs
import compatibility
import run_title
import visual_frames

TOOLS = Path(__file__).resolve().parent
SHARED = TOOLS / "regression.example.toml"
AUDIO = TOOLS / "audio_regression.example.toml"
GAMES = TOOLS / "game_regression.example.toml"


def scenario_summary(groups: dict[str, compatibility.Row]) -> str:
    """Keep inconclusive or mixed comparisons separate from verified changes."""
    changes: dict[str, list[str]] = {}
    for name, group in sorted(groups.items()):
        label = group.get("change", "uncompared")
        if label == "uncompared":
            continue
        frame = group.get("first_frame")
        detail = f" (first difference at frame {frame})" if frame is not None else ""
        changes.setdefault(label, []).append(f"`{name}`{detail}")
    return "".join(
        f"- **{label.capitalize()}** {', '.join(names)}\n" for label, names in changes.items()
    )


def game_plan(plan: Path, baseline: Path) -> list[compatibility.Row]:
    """Reject exploratory plans and incomplete evidence before launching any game."""
    expected = {
        s["name"]: s["title_id"]
        for s in tomllib.loads(GAMES.read_text(encoding="utf-8-sig"))["scenario"]
    }
    scenarios = tomllib.loads(plan.read_text(encoding="utf-8-sig"))["scenario"]
    if {s["name"]: s.get("title_id") for s in scenarios} != expected:
        raise ValueError("use all six game names and title IDs from the example")
    for s in scenarios:
        if (
            s.get("repeat") != 3
            or not s.get("controller")
            or not s.get("review_goal")
            or not s.get("checkpoints")
            or not s.get("visual_frames")
            or set(s.get("present", {})) != {"max_gap_seconds", "max_slowdown_percent"}
        ):
            raise ValueError(f"{s['name']}: incomplete replay, review or timing settings")
    rows = compatibility.scenarios(plan)
    paths = compatibility.baseline_paths(rows, baseline, None)
    files = [(path / "summary.json" if path.is_dir() else path).stat() for path in paths.values()]
    if len({(file.st_dev, file.st_ino) for file in files}) != len(paths):
        raise ValueError("each baseline attempt needs its own summary")
    goals = {row["name"]: row["review_goal"] for row in rows}
    for item in json.loads(baseline.read_bytes())["attempts"]:
        if item.get("review_goal") != goals[item["name"]]:
            raise ValueError(f"{item['name']}: review goal differs from baseline")
    reference = None
    for row in rows:
        image = run_title.digest(Path(row["argv"][0]))
        first = None
        for attempt in range(1, 4):
            run = compare_runs.load(paths[row["name"], attempt])
            identity = tuple(run["provenance"].get(key) for key in ("host", "exe", "dll"))
            if reference is None:
                reference = identity
            if not all(identity) or identity != reference:
                raise ValueError(f"{row['name']} #{attempt}: inconsistent baseline host or build")
            sequence = run["settings"].get("options", {}).get("CXBX_INPUT_POLL_SEQUENCE")
            if (
                run.get("scenario") != row["name"]
                or run.get("title_id") != expected[row["name"]]
                or run["provenance"].get("xbe") != image
                or not run["settings"].get("verify_pad")
                or f"CXBX_INPUT_POLL_SEQUENCE={sequence}" not in row["argv"]
                or compatibility.assess(row, run) != "pass"
            ):
                raise ValueError(f"{row['name']} #{attempt}: incomplete baseline evidence")
            if first is None:
                first = run
            elif compare_runs.input_mismatches(first, run) or visual_frames.first_change(
                first, run
            ):
                raise ValueError(f"{row['name']} #{attempt}: inconsistent baseline")
    return rows


def nightly(
    exe: Path, out: Path, reference: Path | None, games: Path | None, baseline: Path | None
) -> int:
    # Never mix stale batch files or overwrite a reference on a rerun.
    out.mkdir(parents=True, exist_ok=False)
    results: dict[str, int] = {}
    details = []
    summary = out / "summary.md"

    def check(name: str, action: Callable[[Path], int]) -> None:
        folder = out / name
        folder.mkdir()
        count = 0
        with (
            (folder / "nightly.log").open("w", encoding="utf-8") as log,
            contextlib.redirect_stdout(log),
            contextlib.redirect_stderr(log),
        ):
            try:
                code = action(folder)
                batch = json.loads((folder / "batch.json").read_bytes())
                count = len(batch["attempts"])
                if changes := scenario_summary(batch.get("scenarios", {})):
                    details.append(f"\n#### {name.capitalize()}\n\n{changes}")
            except OSError, ValueError, KeyError, TypeError, AttributeError, SystemExit:
                traceback.print_exc()
                code = 2
        results[name] = code
        status = {0: "passed", 1: "failed", 2: "inconclusive"}[code]
        detail = "dashboard.html" if (folder / "dashboard.html").is_file() else "nightly.log"
        line = f"| [{name}]({name}/{detail}) | {status} | {count} |"
        print(line, flush=True)
        with summary.open("a", encoding="utf-8") as report:
            print(line, file=report)

    def shared_reference(folder: Path) -> int:
        if not reference or reference.samefile(exe):
            raise ValueError("provide a separate trusted reference build")
        return compatibility.execute(
            compatibility.scenarios(SHARED), folder, reference.resolve(), None, None, dashboard=True
        )

    def shared_candidate(folder: Path) -> int:
        prior = out / "reference" / "batch.json" if results["reference"] == 0 else None
        return compatibility.execute(
            compatibility.scenarios(SHARED), folder, exe, prior, None, dashboard=True
        )

    def audio(folder: Path) -> int:
        return compatibility.execute(
            compatibility.scenarios(AUDIO), folder, exe, None, None, dashboard=True
        )

    def retail(folder: Path) -> int:
        if not games or not baseline:
            raise ValueError("configure a private game plan and its reviewed batch.json")
        return compatibility.execute(
            game_plan(games, baseline), folder, exe, baseline, None, dashboard=True
        )

    summary.write_text(
        "### Nightly regression checks\n\n| Check | Result | Attempts |\n|---|---|---:|\n",
        encoding="utf-8",
    )
    check("reference", shared_reference)
    # A missing or broken reference must not prevent independent functional checks.
    check("comparison" if results["reference"] == 0 else "standalone", shared_candidate)
    check("audio", audio)
    check("games", retail)
    with summary.open("a", encoding="utf-8") as report:
        report.writelines(details)
    return 1 if 1 in results.values() else max(results.values())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check-games", action="store_true", help="validate reviewed evidence without launching"
    )
    parser.add_argument("--exe", type=Path, help="candidate cxbx.exe")
    parser.add_argument("--out", type=Path, help="new private results directory")
    parser.add_argument("--reference", type=Path, default=os.getenv("CXBX_NIGHTLY_REFERENCE"))
    parser.add_argument("--games", type=Path, default=os.getenv("CXBX_NIGHTLY_GAMES"))
    parser.add_argument("--baseline", type=Path, default=os.getenv("CXBX_NIGHTLY_BASELINE"))
    args = parser.parse_args()
    try:
        if args.check_games:
            if not args.games or not args.baseline:
                parser.error("--check-games needs --games and --baseline")
            rows = game_plan(args.games, args.baseline)
            for row in rows:
                print(
                    f"{row['name']} passed {row['repeat']} evidence checks for {row['review_goal']}"
                )
            return 0
        if not args.exe or not args.out:
            parser.error("provide --exe and --out to run the nightly checks")
        code = nightly(args.exe.resolve(), args.out, args.reference, args.games, args.baseline)
        print(args.out / "summary.md")
        return code
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        print(f"nightly: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
