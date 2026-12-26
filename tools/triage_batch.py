#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rank recurring symptoms across saved compatibility batches without launching guests."""

import argparse
import hashlib
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any

type Row = dict[str, Any]


def signals(attempt: Row, summary: Row, diagnosis: Row) -> set[str]:
    labels = set()
    outcome = attempt.get("outcome", "")
    if outcome.startswith("guest error") or outcome == "fatal":
        labels.add(outcome)
        crash = summary.get("crash") or {}
        if crash.get("location") and crash.get("image") and crash.get("identity") == "hash":
            labels.add(f"{outcome} in {crash['image']} at {crash['location']}")
    if attempt.get("present_issue") and attempt["status"] == "fail":
        labels.add("presentation stall")
    if attempt.get("dim_frames"):
        labels.add("dim frame")
    if attempt.get("scenes", {}).get("first_missing"):
        labels.add("visual checkpoint")
    for ordinal in diagnosis.get("unimplemented_ordinals", {}):
        labels.add(f"kernel ordinal {ordinal}")
    if draw := diagnosis.get("gpu", {}).get("first_refused_draw"):
        labels.add(f"refused draw {draw['api']} {draw['reason']}")
    for op, row in diagnosis.get("audit", {}).get("first_file_issues", {}).items():
        if op in (
            "open",
            "read",
            "read-completion",
            "write",
            "resolve",
            "short_read",
            "short_write",
        ):
            labels.add(f"file {op} {row['status']}")
    if summary.get("log", {}).get("silent_audio"):
        labels.add("silent audio")
    if attempt["status"] in ("fail", "different") and (
        not labels or attempt.get("issue_kind") == "Checkpoint failure"
    ):
        labels.add(attempt.get("issue_kind") or "unclassified difference")
    return labels


def collect(batch: Path) -> list[Row]:
    data = json.loads(batch.read_bytes())
    if (
        data.get("schema_version") != 1
        or not isinstance(data.get("attempts"), list)
        or not data["attempts"]
    ):
        raise ValueError(f"{batch}: expected a nonempty compatibility batch")
    records = []
    seen = set()
    root = batch.resolve().parent
    for attempt in data["attempts"]:
        key_pair = (attempt["name"], attempt["attempt"])
        if (
            not isinstance(key_pair[0], str)
            or type(key_pair[1]) is not int
            or key_pair[1] < 1
            or key_pair in seen
            or attempt["status"]
            not in {"pass", "fail", "different", "inconclusive", "error", "observed"}
        ):
            raise ValueError(f"{batch}: invalid or duplicate attempt")
        seen.add(key_pair)
        item: Row = dict(
            batch=str(batch),
            name=attempt["name"],
            attempt=attempt["attempt"],
            status=attempt["status"],
            signals=[],
        )
        records.append(item)
        if not attempt.get("summary") and attempt["status"] == "error":
            item["error"] = attempt.get("error", "runner error")
            continue
        path = (root / attempt["summary"]).resolve()
        if path.name != "summary.json" or not path.is_relative_to(root):
            raise ValueError("expected a summary within the batch")
        summary = json.loads(path.read_bytes())
        if summary.get("schema_version") != 1 or summary.get("scenario") != attempt["name"]:
            raise ValueError(f"{path}: wrong scenario or schema")
        report = path.with_name("diagnosis.json")
        diagnosis = {}
        if report.is_file():
            if not report.resolve().is_relative_to(root):
                raise ValueError("diagnosis outside the batch")
            diagnosis = json.loads(report.read_bytes())
            if diagnosis.get("provenance") != summary.get("provenance"):
                raise ValueError("diagnosis and summary have different provenance")
        identity = summary.get("provenance", {})
        log, settings = summary["log"], summary["settings"]
        expected = settings.get("checkpoints", [])
        reached = log.get("checkpoints", [])
        if expected[: len(reached)] != reached:
            raise ValueError(f"{path}: inconsistent checkpoints")
        route = [
            summary.get(k)
            for k in (
                "scenario",
                "profile",
                "title_profile",
                "profile_environment",
                "environment_overrides",
                "settings",
            )
        ]
        route.extend(identity.get(k) for k in ("xbe", "exe", "dll", "host"))
        route.append(attempt.get("scene_reference"))
        fingerprint = hashlib.sha256(json.dumps(route, sort_keys=True).encode()).hexdigest()
        if not all(identity.get(k) for k in ("xbe", "exe", "dll")):
            fingerprint = str(path)
        key = summary.get("title_id")
        if not key or key in ("00000000", "FFFF0002"):
            key = identity.get("xbe")
        item.update(
            title=key,
            route=fingerprint,
            summary=str(path),
            exe=identity.get("exe"),
            dll=identity.get("dll"),
            diagnosed=bool(diagnosis),
            replay_issue=attempt.get("replay_issue"),
            file_issues=diagnosis.get("audit", {}).get("first_file_issues", {}),
            thread_sample=summary.get("thread_sample", {}).get("status"),
            last_events=diagnosis.get("progress", {}).get("last_events", []),
            outcome=attempt.get("outcome"),
            last=reached[-1] if reached else None,
            missing=expected[len(reached)]
            if len(reached) < len(expected)
            else attempt.get("scenes", {}).get("first_missing"),
            signals=sorted(signals(attempt, summary, diagnosis)),
        )
    return records


def rank(records: list[Row]) -> Row:
    groups: dict[str, list[Row]] = defaultdict(list)
    routes: dict[str, list[Row]] = defaultdict(list)
    seen = set()
    for row in records:
        if path := row.get("summary"):
            if path in seen:
                raise ValueError(f"duplicate summary: {path}")
            seen.add(path)
            routes[row["route"]].append(row)
        for label in row["signals"]:
            groups[label].append(row)
    ranked = []
    for label, rows in groups.items():
        failures = [r for r in rows if r["status"] in ("fail", "different")]
        if not failures:
            continue
        titles = sorted({r["title"] for r in failures if r["title"]})
        ranked.append(
            dict(
                signal=label,
                titles=titles,
                failures=len(failures),
                passing_with_signal=sum(r["status"] == "pass" for r in rows),
                example=failures[0]["summary"],
            )
        )
    ranked.sort(
        key=lambda r: (
            r["signal"] == "unclassified difference",
            -len(r["titles"]),
            -r["failures"],
            r["passing_with_signal"],
            r["signal"],
        )
    )
    runs = []
    for key, rows in routes.items():
        runs.append(
            dict(
                name=rows[0]["name"],
                route=key,
                attempts=len(rows),
                statuses=dict(Counter(r["status"] for r in rows)),
                first_missing=dict(Counter(r["missing"] for r in rows if r["missing"])),
            )
        )
    return dict(
        schema_version=1,
        statuses=dict(Counter(r["status"] for r in records)),
        signals=ranked,
        routes=runs,
        attempts=records,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("batch", type=Path, nargs="+", help="one or more batch.json files")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    try:
        result = rank([r for path in args.batch for r in collect(path)])
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            print("Attempts", result["statuses"])
            print("Signals in failing attempts are leads, including any also seen on passes.")
            for group in result["signals"]:
                print(
                    group["signal"],
                    "titles",
                    len(group["titles"]),
                    "failures",
                    group["failures"],
                    "passes",
                    group["passing_with_signal"],
                )
                print(" ", group["example"])
            for route in result["routes"]:
                print(
                    route["name"],
                    route["route"][:12],
                    route["statuses"],
                    "missing",
                    route["first_missing"],
                )
        return 0
    except (OSError, ValueError, TypeError, KeyError, AttributeError) as error:
        print(f"triage_batch: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
