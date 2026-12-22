#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare a timed or replayed gameplay window across two compatibility batches."""

import argparse
import json
import math
import statistics
import sys
from pathlib import Path
from typing import Any

import compare_runs
import frame_profile

type Row = dict[str, Any]
type Attempts = dict[tuple[str, int], Path]


def attempts(path: Path) -> Attempts:
    batch = json.loads(path.read_bytes())
    if not isinstance(batch, dict) or batch.get("schema_version") != 1:
        raise ValueError(f"{path}: expected batch schema 1")
    items = batch.get("attempts")
    if not isinstance(items, list) or not items:
        raise ValueError(f"{path}: missing attempts")
    result: Attempts = {}
    root = path.resolve().parent
    for item in items:
        name, number = item["name"], item["attempt"]
        if not isinstance(name, str) or not name or type(number) is not int or number < 1:
            raise ValueError(f"{path}: invalid attempt identity")
        if (name, number) in result or item["status"] != "pass":
            raise ValueError(f"{name} #{number}: expected one passing attempt")
        summary = (root / item["summary"]).resolve()
        if not summary.is_relative_to(root) or summary.name != "summary.json":
            raise ValueError(f"{name} #{number}: expected a summary inside the batch")
        if summary in result.values():
            raise ValueError(f"{name} #{number}: reused summary")
        result[name, number] = summary
    for name in {key[0] for key in result}:
        numbers = sorted(n for title, n in result if title == name)
        if numbers != list(range(1, len(numbers) + 1)):
            raise ValueError(f"{name}: missing attempt")
    return result


def select_frames(
    log: Path, start: int, end: int, minimum: int, frame_range: tuple[int, int] | None
) -> list[Row]:
    rows, diagnostics = frame_profile.scan(log)
    if any(diagnostics[k] for k in ("missing", "resets", "malformed", "limit_reached")):
        raise ValueError(f"{log}: incomplete frame profile")
    if frame_range:
        first, last = frame_range
        # scan excludes the initial presentation. Reject gaps before indexing.
        if first < 1 or last < first or last > len(rows) or last - first + 1 < minimum:
            raise ValueError(f"{log}: insufficient coverage of the requested frame range")
        return rows[first - 1 : last]
    elapsed = 0
    selected = []
    for row in rows:
        elapsed += row["wall"]
        # Select by presentation time. Preserve long frames crossing the start.
        if start < elapsed <= end:
            selected.append(row)
    if elapsed < end or len(selected) < minimum:
        raise ValueError(f"{log}: insufficient coverage of the requested window")
    return selected


def frame_detail(row: Row) -> Row:
    return {
        "frame": row["frame"],
        "line": row["line"],
        "shader": row["shader"],
        "costs": frame_profile.averages([row]),
    }


def workload(reference: list[Row], current: list[Row]) -> Row:
    # Compares submitted work, independent of CPU and GPU timings. Equal counts
    # cannot prove identical vertices, textures or rendered images.
    fields = ("draws", "uploads", "bytes", "reads", "scanout_width", "scanout_height")
    matched = 0
    first = None
    for a, b in zip(reference, current, strict=True):
        if all(a[k] == b[k] for k in fields):
            matched += 1
        elif first is None:
            first = {
                "frame": a["frame"],
                "changes": {k: [a[k], b[k]] for k in fields if a[k] != b[k]},
            }
    return {"matching_frames": matched, "total_frames": len(current), "first_difference": first}


def recurring_frames(pairs: list[Row]) -> list[int]:
    """Find the same outliers across all attempts, excluding ties at p99."""
    common: set[int] | None = None
    for pair in pairs:
        for label in ("baseline", "candidate"):
            run = pair[label]
            outliers = {
                row["frame"]
                for row in run["slowest_percent"]["examples"]
                if row["costs"]["wall"] > run["p99_ms"]
            }
            common = outliers if common is None else common & outliers
    return sorted(common or ())


def measure(log: Path, start: int, end: int, minimum: int) -> Row:
    return summarize(select_frames(log, start, end, minimum, None), log)


def summarize(selected: list[Row], log: Path) -> Row:
    stats = frame_profile.summarize(selected)
    costs = frame_profile.averages(selected)
    ordered = sorted(selected, key=lambda r: r["wall"], reverse=True)
    tail = ordered[: math.ceil(len(ordered) / 100)]
    mean = statistics.mean(row["wall"] for row in selected) / 1000
    if mean <= 0 or stats["p95_ms"] <= 0:
        raise ValueError(f"{log}: invalid frame durations")
    return {
        "frames": len(selected),
        "mean_ms": mean,
        "p95_ms": stats["p95_ms"],
        "p99_ms": stats["p99_ms"],
        "within_60hz": stats["within_60hz"],
        "gpu_samples": stats["gpu_samples"],
        "worst": frame_detail(stats["worst"]),
        "slowest_percent": {
            "frames": len(tail),
            "costs": frame_profile.averages(tail),
            "gpu_samples": sum(r["gpu"] >= 0 for r in tail),
            "examples": [frame_detail(r) for r in tail[:5]],
        },
        "costs": costs,
    }


def compare(
    baseline: Path,
    candidate: Path,
    start: int,
    end: int,
    minimum: int,
    budget: float | None,
    *,
    frame_range: tuple[int, int] | None = None,
) -> Row:
    if start < 0 or end <= start or minimum < 1:
        raise ValueError("use a nonempty time window and a positive minimum frame count")
    if budget is not None and (not math.isfinite(budget) or budget < 0):
        raise ValueError("slowdown must be finite and nonnegative")
    old, new = attempts(baseline), attempts(candidate)
    if old.keys() != new.keys():
        raise ValueError("scenario names and attempt numbers must match")
    groups: dict[str, list[Row]] = {}
    builds: dict[str, tuple[str, str]] = {}
    host = None
    references: dict[str, Row] = {}
    reference_frames: list[Row] = []
    for name, number in sorted(old):
        pair: Row = {"attempt": number}
        for label, paths in (("baseline", old), ("candidate", new)):
            path = paths[name, number]
            run = compare_runs.load(path)
            provenance = run["provenance"]
            host = host or provenance["host"]
            build = (provenance["exe"], provenance["dll"])
            if not host or host != provenance["host"] or builds.setdefault(label, build) != build:
                raise ValueError(f"{name} #{number}: inconsistent host or build identity")
            reference = references.setdefault(name, run)
            mismatch = compare_runs.input_mismatches(reference, run)
            if run["scenario"] != name or mismatch:
                raise ValueError(f"{name} #{number}: incompatible inputs {mismatch}")
            if issue := compare_runs.replay_issue(run):
                raise ValueError(f"{name} #{number}: {issue}")
            checkpoints = run["settings"].get("checkpoints")
            if (
                compare_runs.outcome(run) != "deadline"
                or not checkpoints
                or run["log"]["checkpoints"] != checkpoints
            ):
                raise ValueError(f"{name} #{number}: missing progress or early exit")
            log = path.with_name("run.log")
            selected = select_frames(log, start, end, minimum, frame_range)
            pair[label] = summarize(selected, log)
            if frame_range:
                if not run["settings"].get("verify_pad") or not run["log"].get("recorded_pad"):
                    raise ValueError(
                        f"{name} #{number}: frame ranges require verified controller replay"
                    )
                if number == 1 and label == "baseline":
                    reference_frames = selected
                pair[label]["workload"] = workload(reference_frames, selected)
        groups.setdefault(name, []).append(pair)

    scenarios = []
    for name, pairs in groups.items():
        metrics = {}
        for key in ("mean_ms", "p95_ms", "p99_ms"):
            a, b = (
                statistics.median(pair[label][key] for pair in pairs)
                for label in ("baseline", "candidate")
            )
            metrics[key] = {"baseline": a, "candidate": b, "change_percent": 100 * (b / a - 1)}
        comparable = not frame_range or all(
            pair[side]["workload"]["first_difference"] is None
            for pair in pairs
            for side in ("baseline", "candidate")
        )
        failures = [
            key
            for key in ("mean_ms", "p95_ms")
            if comparable
            and budget is not None
            and metrics[key]["candidate"] > metrics[key]["baseline"] * (1 + budget / 100)
        ]
        # A missing GPU timestamp or CPU counter must not turn into zero.
        cost_medians: Row = {}
        for field in (
            "draws",
            "wait",
            "gpu",
            "cpu_draw",
            "transform",
            "stage",
            "texture",
            "uploads",
            "bytes",
            "submits",
            "scanout",
            "expand",
            *frame_profile.BYTE_COUNTS,
            *frame_profile.TEXTURE_FIELDS,
        ):
            values = {}
            for side in ("baseline", "candidate"):
                samples = [pair[side]["costs"][field] for pair in pairs]
                values[side] = None if None in samples else statistics.median(samples)
            cost_medians[field] = values
        scenarios.append(
            {
                "name": name,
                "metrics": metrics,
                "cost_medians": cost_medians,
                "regressions": failures,
                **(
                    {
                        "workload_matches": comparable,
                        "recurring_frames": recurring_frames(pairs) if comparable else None,
                    }
                    if frame_range
                    else {}
                ),
                "attempts": pairs,
            }
        )
    return {
        "schema_version": 1,
        "host": host,
        "builds": builds,
        **(
            {"frame_range": list(frame_range)}
            if frame_range
            else {"start_seconds": start / 1e6, "end_seconds": end / 1e6}
        ),
        "minimum_frames": minimum,
        "max_slowdown_percent": budget,
        "scenarios": scenarios,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path, help="reference batch.json")
    parser.add_argument("candidate", type=Path, help="new batch.json")
    parser.add_argument("--start", type=int, help="seconds after first present (45)")
    parser.add_argument("--end", type=int, help="seconds after first present (80)")
    parser.add_argument(
        "--frame-range",
        type=int,
        nargs=2,
        metavar=("FIRST", "LAST"),
        help="compare inclusive presentation numbers with verified controller replay",
    )
    parser.add_argument("--min-frames", type=int, default=300)
    parser.add_argument(
        "--max-slowdown",
        type=float,
        metavar="PERCENT",
        help="fail if the median attempt mean or p95 exceeds this slowdown",
    )
    args = parser.parse_args(argv)
    if args.frame_range and (args.start is not None or args.end is not None):
        parser.error("--frame-range cannot be combined with --start or --end")
    try:
        report = compare(
            args.baseline,
            args.candidate,
            (45 if args.start is None else args.start) * 1_000_000,
            (80 if args.end is None else args.end) * 1_000_000,
            args.min_frames,
            args.max_slowdown,
            frame_range=tuple(args.frame_range) if args.frame_range else None,
        )
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        print(f"Frame comparison inconclusive: {error}", file=sys.stderr)
        return 2
    print(json.dumps(report, indent=2))
    if args.max_slowdown is not None and any(
        s.get("workload_matches") is False for s in report["scenarios"]
    ):
        print("Frame comparison inconclusive: rendering counters diverged", file=sys.stderr)
        return 2
    return int(any(s["regressions"] for s in report["scenarios"]))


if __name__ == "__main__":
    raise SystemExit(main())
