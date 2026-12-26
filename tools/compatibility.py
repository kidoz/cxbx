#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run explicitly listed trusted XBEs serially and compare repeated scenarios."""

import argparse
import contextlib
import importlib.util
import json
import math
import os
import statistics
import sys
import tempfile
import tomllib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import audio_regression
import check_scenes
import compare_runs
import compat_dashboard
import diagnose
import draw_inspector
import present_progress
import run_title
import tool_config
import trace_analysis
import trace_report
import visual_frames
from xbe_metadata import Image

type Row = dict[str, Any]


sequence = run_title.controller_sequence


def recorded_input(
    run: Row, name: str, xbe: Path, timed: list[list[int]], seconds: float
) -> list[list[int]]:
    settings, log = run["settings"], run["log"]
    if (
        run["scenario"] != name
        or run["provenance"]["xbe"] != run_title.digest(xbe)
        or compare_runs.outcome(run) != "deadline"
        or not settings.get("record_pad")
        or settings["options"].get("CXBX_INPUT_STATE_SEQUENCE") != sequence(timed, seconds)
        or log.get("pad_overflow")
        or run.get("recording_error")
    ):
        raise ValueError(f"{name}: incompatible or incomplete input recording")
    recorded: list[list[int]] = log.get("recorded_pad", [])
    sequence(recorded, seconds, by_poll=True)
    # A short press can fall between two reads even in a passing timed run.
    expected: list[list[int]] = []
    for frame in timed:
        state = frame[1:] + [0] * (14 - len(frame))
        if not expected or expected[-1] != state:
            expected.append(state)
    if [frame[1:] for frame in recorded] != expected:
        raise ValueError(
            f"{name}: captured {len(recorded)} transitions, expected {len(expected)}. "
            "Check button durations and allow time for startup before the deadline"
        )
    return recorded


@dataclass
class Plan:
    path: Path
    entries: list[Row]
    omitted: tuple[str, ...]


def read_plan(path: Path, only: list[str] | None = None) -> Plan:
    """Resolve names before accessing any XBE, controller or saved run."""
    data = tomllib.loads(path.read_text(encoding="utf-8-sig"))
    if set(data) != {"scenario"} or not isinstance(data["scenario"], list) or not data["scenario"]:
        raise ValueError("expected [[scenario]] entries")
    names: set[str] = set()
    entries = []
    omitted = []
    selected = set(only or [])
    for entry in data["scenario"]:
        name = entry.get("name") if isinstance(entry, dict) else None
        if not isinstance(name, str) or not name.strip() or name in names:
            raise ValueError("scenario names must be nonempty and unique")
        names.add(name)
        if selected and name not in selected:
            omitted.append(name)
            continue
        seconds = entry.setdefault("seconds", 30)
        repeat = entry.setdefault("repeat", 1)
        if (
            type(seconds) not in (int, float)
            or not math.isfinite(seconds)
            or not 0 < seconds <= 86400
            or type(repeat) is not int
            or not 1 <= repeat <= 100
        ):
            raise ValueError(f"{name}: invalid seconds or repeat count")
        entries.append(entry)
    if unknown := selected - names:
        raise ValueError(f"unknown scenarios: {sorted(unknown)}")
    return Plan(path, entries, tuple(omitted))


def scenarios(
    path: Path | Plan,
    *,
    record_input: bool = False,
    replay_input: Path | None = None,
    swap_input: bool = False,
) -> list[Row]:
    plan = read_plan(path) if isinstance(path, Path) else path
    recordings = {}
    if replay_input:
        recordings = baseline_paths(
            [{"name": s["name"], "repeat": 1} for s in plan.entries],
            replay_input,
            None,
            omitted=plan.omitted,
        )
    rows: list[Row] = []
    for entry in plan.entries:
        s = entry.copy()
        if set(s) - {
            "name",
            "xbe",
            "seconds",
            "shots",
            "profile",
            "env",
            "input",
            "poll_input",
            "controller",
            "record_pad",
            "title_id",
            "review_goal",
            "scene_checks",
            "visual_frames",
            "visual_tolerance",
            "visual_min_mean_rgb",
            "audio",
            "audio_source",
            "audio_prime",
            "checkpoints",
            "crc_range",
            "expect",
            "no_title_profile",
            "repeat",
            "performance",
            "present",
            "trace",
            "trace_trigger",
            "compact_mmio",
        }:
            raise ValueError("unknown scenario option")
        name = s["name"]
        xbe = (plan.path.parent / s["xbe"]).resolve()
        if xbe.suffix.lower() != ".xbe" or not xbe.is_file():
            raise ValueError(f"{name}: missing XBE {xbe}")
        if "title_id" in s:
            actual = run_title.read_xbe_info(xbe)["title_id"]
            if s["title_id"] != f"{actual:08X}":
                raise ValueError(f"{name}: unexpected XBE title ID {actual:08X}")
        if "review_goal" in s and (
            not isinstance(s["review_goal"], str) or not s["review_goal"].strip()
        ):
            raise ValueError(f"{name}: provide a nonempty review goal")
        if "controller" in s:
            if "input" in s or "poll_input" in s:
                raise ValueError("controller cannot be combined with inline input")
            recording = plan.path.parent / s["controller"]
            s["poll_input"] = run_title.read_controller(recording)
        seconds = s["seconds"]
        shots = s.get("shots", 0)
        repeat = s["repeat"]
        if type(shots) is not int or not 0 <= shots <= 10000:
            raise ValueError(f"{name}: invalid shots")
        for flag in ("performance", "no_title_profile", "compact_mmio", "record_pad"):
            if type(s.get(flag, False)) is not bool:
                raise ValueError(f"{name}: {flag} must be a boolean")
        profile = s.get("profile", "default")
        expect = s.get("expect", "deadline")
        if profile not in run_title.PROFILES or expect not in ("clean exit", "deadline", "reboot"):
            raise ValueError(f"{name}: invalid profile or expected outcome")
        markers = s.get("checkpoints", [])
        if not isinstance(markers, list) or not all(
            isinstance(m, str) and m.strip() and not m.startswith("-") for m in markers
        ):
            raise ValueError("checkpoints must be nonempty log strings")
        env = s.get("env", {})
        if not isinstance(env, dict) or any(
            not k.startswith("CXBX_")
            or not k.isidentifier()
            or k != k.upper()
            or not isinstance(v, str)
            for k, v in env.items()
        ):
            raise ValueError("env must be a table of uppercase CXBX_ strings")
        env = env.copy()
        if {
            "CXBX_INPUT_STATE_SEQUENCE",
            "CXBX_INPUT_POLL_SEQUENCE",
            "CXBX_INPUT_SWAP_SEQUENCE",
        } & env.keys() or ("input" in s and "poll_input" in s):
            raise ValueError("provide exactly one input sequence using input or poll_input")
        if "trace" in s and (
            not isinstance(s["trace"], str)
            or s["trace"] not in trace_report.PRESETS
            or "CXBX_TRACE_EVT_FILE" in env
        ):
            raise ValueError("trace needs a known preset and manages its own event file")
        if "trace_trigger" in s and (
            not isinstance(s["trace_trigger"], str)
            or s["trace_trigger"] not in trace_analysis.TRIGGERS
            or "CXBX_TRACE_EVT_FILE" in env
            or "CXBX_TRACE_TRIGGER" in env
        ):
            raise ValueError("use a known trace_trigger without a manual trigger or output path")
        if "input" in s and os.environ.get("CXBX_INPUT_POLL_SEQUENCE"):
            raise ValueError("inherited CXBX_INPUT_POLL_SEQUENCE overrides timed input")
        if os.environ.get("CXBX_INPUT_SWAP_SEQUENCE") and ("input" in s or "poll_input" in s):
            raise ValueError("inherited CXBX_INPUT_SWAP_SEQUENCE conflicts with plan input")
        if record_input or replay_input or swap_input:
            if (
                "input" not in s
                or (not swap_input and not s.get("performance"))
                or expect != "deadline"
                or "timed input injection active" not in markers
                or s.get("record_pad")
            ):
                raise ValueError(
                    f"{name}: use timed input, a deadline and an injection checkpoint. "
                    "Recording and poll replay require a performance plan"
                )
            if swap_input:
                timed = s.pop("input")
                sequence(timed, seconds)
                swaps = [[(frame[0] * 60 + 500) // 1000, *frame[1:]] for frame in timed]
                env["CXBX_INPUT_SWAP_SEQUENCE"] = sequence(swaps, seconds, by_poll=True)
                markers = [
                    "swap input injection active" if m == "timed input injection active" else m
                    for m in markers
                ]
            elif replay_input:
                source = recordings[name, 1].resolve()
                if (
                    not source.is_relative_to(replay_input.resolve().parent)
                    or source.name != "summary.json"
                ):
                    raise ValueError(f"{name}: expected a summary inside the recording batch")
                s["poll_input"] = recorded_input(
                    compare_runs.load(source), name, xbe, s.pop("input"), seconds
                )
                markers = [
                    "poll input injection active" if m == "timed input injection active" else m
                    for m in markers
                ]
            else:
                repeat = 1
                s["record_pad"] = True
                s["performance"] = False
        if "input" in s:
            env["CXBX_INPUT_STATE_SEQUENCE"] = sequence(s["input"], seconds)
        if "poll_input" in s:
            env["CXBX_INPUT_POLL_SEQUENCE"] = sequence(s["poll_input"], seconds, by_poll=True)
        if s.get("performance"):
            env["CXBX_FRAME_PROFILE"] = "1"
            env["CXBX_VK_PROFILE"] = "1"
        argv = [
            str(xbe),
            "--scenario",
            name,
            "--profile",
            profile,
            "--seconds",
            str(seconds),
            "--shots",
            str(shots),
            "--isolated-data",
        ]
        if expect != "deadline":
            argv.append("--sample-timeout")
        if s.get("no_title_profile"):
            argv.append("--no-title-profile")
        if "present" in s:
            present_progress.validate(s["present"])
            if "CXBX_PRESENT_STATS" in env:
                raise ValueError("present checks manage CXBX_PRESENT_STATS")
            for key, value in s["present"].items():
                argv.extend(["--present-" + key.replace("_", "-"), str(value)])
        if s.get("record_pad"):
            if "input" not in s or s.get("performance"):
                raise ValueError("record_pad requires a timed, functional input scenario")
            argv.append("--record-pad")
        if "audio_source" in s:
            if s["audio_source"] not in ("endpoint", "process") or "audio" not in s:
                raise ValueError("audio_source requires audio checks and endpoint or process")
            argv.extend(["--audio-source", s["audio_source"]])
        if "audio_prime" in s:
            if (
                s["audio_prime"] is not True
                or s.get("audio_source") != "process"
                or not isinstance(s.get("audio"), dict)
                or not s.get("audio", {}).get("tones")
            ):
                raise ValueError("audio_prime requires process capture and a tone probe")
            argv.append("--audio-prime")
        if "audio" in s:
            audio_regression.validate(s["audio"])
            if "min_present_seconds" in s["audio"] and s.get("audio_source") != "process":
                raise ValueError("min_present_seconds requires process audio")
            if s.get("performance") or "CXBX_TRACE_EVT_FILE" in env or "trace_trigger" in s:
                raise ValueError("use audio checks separately from performance or partial traces")
            for key, value in s["audio"].items():
                if key == "tones":
                    value = (plan.path.parent / value).resolve()
                    audio_regression.tones(value)
                argv.extend(["--audio-" + key.replace("_", "-"), str(value)])
        if "CXBX_VISUAL_FRAMES" in env or "CXBX_RECORD_PAD" in env:
            raise ValueError("use visual_frames and replay a saved controller recording")
        if "visual_min_mean_rgb" in s:
            visual_frames.validate(s.get("visual_frames"))
            limits = s["visual_min_mean_rgb"]
            if (
                not isinstance(limits, list)
                or len(limits) != len(s["visual_frames"])
                or any(type(v) is not int or not 1 <= v <= 255 for v in limits)
            ):
                raise ValueError("visual_min_mean_rgb requires one integer 1..255 per frame")
        if "visual_tolerance" in s:
            if "visual_frames" not in s:
                raise ValueError("visual_tolerance requires visual_frames")
            visual_frames.validate_tolerance(s["visual_tolerance"])
            argv.extend(["--visual-tolerance", *map(str, s["visual_tolerance"])])
        if "visual_frames" in s:
            visual_frames.validate(s["visual_frames"])
            if s.get("performance"):
                raise ValueError("measure performance separately from visual readback")
            for frame in s["visual_frames"]:
                argv.extend(["--visual-frame", str(frame)])
        scenes = None
        if "scene_checks" in s:
            scenes = check_scenes.load(plan.path.parent / s["scene_checks"])
            if not s.get("visual_frames") or s.get("title_id") != scenes["title_id"]:
                raise ValueError(f"{name}: scene checks need visual_frames and matching title_id")
            previous = -1
            for scene in scenes["scene"]:
                first, last = scene["frames"]
                available = [f for f in s["visual_frames"] if first <= f <= last and f > previous]
                if not available:
                    raise ValueError(f"{name}: no ordered visual sample for {scene['name']}")
                previous = available[0]
        if "trace" in s:
            argv.extend(["--trace-preset", s["trace"]])
        if "trace_trigger" in s:
            argv.extend(["--trace-trigger", s["trace_trigger"]])
        if s.get("compact_mmio"):
            argv.append("--compact-mmio")
        for k, v in env.items():
            argv.extend(["--env", f"{k}={v}"])
        for marker in markers:
            argv.extend(["--checkpoint", marker])
        if "crc_range" in s:
            bounds = s["crc_range"]
            if (
                not isinstance(bounds, list)
                or len(bounds) != 2
                or any(type(n) is not int for n in bounds)
                or not 0 <= bounds[0] <= bounds[1] <= 0xFFFFFFFF
                or "CXBX_NV2A_CRC" in env
            ):
                raise ValueError(f"{name}: use crc_range = [first, last] without CXBX_NV2A_CRC")
            argv.extend(["--crc-range", str(bounds[0]), str(bounds[1])])
        rows.append(
            {
                "name": name,
                "argv": argv,
                "expect": expect,
                "repeat": repeat,
                "visual_frames": s.get("visual_frames"),
                "visual_min_mean_rgb": s.get("visual_min_mean_rgb"),
                "audio": "audio" in s,
                "review_goal": s.get("review_goal"),
                **({"scene_checks": scenes} if scenes else {}),
                "checkpoints": markers,
                "input": "input" in s or "poll_input" in s or swap_input,
                **({"swap_input": True} if swap_input else {}),
                **({"timed_input": s["input"]} if record_input else {}),
                "polls": [[index, frame[0]] for index, frame in enumerate(s.get("poll_input", []))],
                "performance": s.get("performance", False),
                "present": s.get("present"),
                "trace": s.get("trace"),
                "trace_trigger": s.get("trace_trigger"),
            }
        )
    return rows


def startup_timeout(row: Row, run: Row) -> bool:
    return (
        row["expect"] != "deadline"
        and compare_runs.outcome(run) in {"deadline", "unknown"}
        and (run.get("missed_deadline") or run.get("stop_reason") == "deadline")
        and any(marker.startswith("#result ") for marker in row["checkpoints"])
        and not run["log"].get("probe_started")
    )


def issue_kind(row: Row, run: Row, attempt: Row) -> str:
    if startup_timeout(row, run):
        return "Probe startup timeout"
    if attempt["outcome"] in ("launch failed", "launcher error", "unknown"):
        return "Launch or runner problem"
    if attempt["status"] == "inconclusive":
        return "Incomplete audio capture" if attempt.get("audio_issues") else "Incomplete evidence"
    if attempt["outcome"] == "deadline" and row["expect"] != "deadline":
        return "Guest timeout"
    if attempt["outcome"] != row["expect"]:
        return "Unexpected guest exit"
    if attempt.get("present_issue"):
        return "Presentation stall"
    if attempt.get("scenes", {}).get("status") == "different":
        return "Visual checkpoint failure"
    if attempt.get("dim_frames"):
        return "Frame below brightness threshold"
    if attempt.get("audio_issues"):
        return "Audio check failed"
    return "Checkpoint failure" if attempt["status"] == "fail" else "Baseline difference"


def assess(row: Row, run: Row, *, allow_solid: bool = False) -> str:
    log = run["log"]
    state = compare_runs.outcome(run)
    if state in ("unknown", "launch failed", "launcher error") or startup_timeout(row, run):
        return "inconclusive"
    if state != row["expect"] or log["checkpoints"] != row["checkpoints"]:
        return "fail"
    if run.get("recording_error"):
        return "inconclusive"
    if row.get("present") != run.get("settings", {}).get("present"):
        return "inconclusive"
    unavailable, stalled = present_progress.check(run)
    if unavailable:
        return "inconclusive"
    if stalled:
        return "fail"
    if row["input"] and not log["input_active"]:
        return "inconclusive"
    if row.get("swap_input") and (
        not run["log"].get("input_swaps") or compare_runs.replay_issue(run)
    ):
        return "inconclusive"
    if row.get("polls") and (
        row["polls"] != log.get("input_polls") or compare_runs.replay_issue(run)
    ):
        return "inconclusive"
    if not compare_runs.has_crc_range(run):
        return "inconclusive"
    if row.get("visual_frames") != run.get("settings", {}).get("visual_frames"):
        return "inconclusive"
    if visual_frames.issues(run, allow_solid=allow_solid):
        return "inconclusive"
    if visual_frames.dim_frames(row, run):
        return "fail"
    if spec := row.get("scene_checks"):
        run["scenes"] = check_scenes.check(spec, run)
        if run["scenes"]["status"] != "match":
            return "fail" if run["scenes"]["status"] == "different" else "inconclusive"
    if row.get("audio") and not run.get("settings", {}).get("audio_checks"):
        return "inconclusive"
    missing, failures = audio_regression.check(run)
    if missing:
        return "inconclusive"
    if failures:
        return "fail"
    if row["performance"] and compare_runs.timing(run).get("windows", 0) < 3:
        return "inconclusive"
    if (row.get("trace") or row.get("trace_trigger")) and run.get("trace", {}).get(
        "status"
    ) != "ok":
        return "inconclusive"
    if "input_release" in log:
        return "observed"
    return "pass" if row["checkpoints"] or row.get("scene_checks") else "observed"


def change_label(attempt: Row) -> str:
    comparison = attempt.get("comparison")
    if not comparison:
        return "uncompared"
    status = attempt["status"]
    verdict = comparison["verdict"]
    if status == "fail" and comparison.get("confirmed_failure"):
        return "regressed"
    if status in ("error", "inconclusive", "observed") or verdict == "inconclusive":
        return "inconclusive"
    if verdict == "fixed":
        return "improved"
    if verdict == "fail":
        return "still failing"
    if status == "fail" or any(
        key.endswith("_slowdown_percent") for key in comparison.get("changes", {})
    ):
        return "regressed"
    return "unchanged" if verdict == "match" else "changed"


def aggregate(attempts: list[Row]) -> dict[str, Row]:
    groups: dict[str, Row] = {}
    for name in sorted({a["name"] for a in attempts}):
        runs = [a for a in attempts if a["name"] == name]
        outcomes = [r.get("outcome", "error") for r in runs]
        medians = [r["timing"]["frame"]["median"] for r in runs if r.get("timing")]
        labels = {change_label(r) for r in runs}
        frames = [
            frame for r in runs if (frame := r.get("comparison", {}).get("first_frame")) is not None
        ]
        groups[name] = {
            "first_frame": min(frames, default=None),
            "change": next(iter(labels)) if len(labels) == 1 else "mixed",
            "attempts": len(runs),
            "outcomes": {k: outcomes.count(k) for k in sorted(set(outcomes))},
            "mixed": len({(r.get("outcome"), r["status"]) for r in runs}) > 1,
            "median_frame_ms": statistics.median(medians) if medians else None,
        }
    return groups


def baseline_paths(
    rows: list[Row],
    baseline: Path,
    fix_target: str | None,
    *,
    recoveries: set[str] | None = None,
    omitted: tuple[str, ...] = (),
) -> dict[tuple[str, int], Path]:
    reference = json.loads(baseline.read_bytes())
    if reference.get("schema_version") != 1 or not isinstance(reference.get("attempts"), list):
        raise ValueError("invalid baseline batch")
    expected = {(r["name"], n) for r in rows for n in range(1, r["repeat"] + 1)}
    attempts = [a for a in reference["attempts"] if a["name"] not in omitted]
    if recoveries is not None:
        # A mix of passing and failing baseline attempts cannot prove a recovery.
        eligible = {r["name"] for r in rows if r["checkpoints"] and not r["performance"]}
        recoveries.update(
            item["name"]
            for item in attempts
            if item["status"] == "fail" and item["name"] in eligible
        )
    paths = {}
    for item in attempts:
        name, number = item["name"], item["attempt"]
        key = (name, number)
        if type(number) is not int or key not in expected or key in paths:
            raise ValueError(f"unexpected or duplicate baseline attempt: {name} #{number}")
        required = "fail" if name == fix_target or (recoveries and name in recoveries) else "pass"
        if item["status"] != required:
            raise ValueError(f"{name} #{number}: expected baseline status {required}")
        paths[key] = baseline.parent / item["summary"]
    if paths.keys() != expected:
        raise ValueError("missing baseline attempts")
    return paths


def compare_fix(row: Row, old: Row, run: Row, status: str) -> Row:
    # A successful fix may change every frame after the old failure point.
    # Require the same inputs and independent evidence of failure and recovery.
    reasons = compare_runs.input_mismatches(old, run)
    if assess(row, old) != "fail":
        reasons.append("baseline does not reproduce the requested failure")
    if row["input"] and not old["log"].get("input_active"):
        reasons.append("baseline input was inactive")
    if run["settings"].get("shots") and not compare_runs.shot(run):
        reasons.append("no representative shot")
    return {
        "verdict": "inconclusive" if reasons else "fixed" if status == "pass" else status,
        "reasons": reasons,
        "outcomes": [compare_runs.outcome(old), compare_runs.outcome(run)],
        "checkpoints": [old["log"]["checkpoints"], run["log"]["checkpoints"]],
    }


def execute(
    rows: list[Row],
    folder: Path,
    exe: Path,
    baseline: Path | None,
    budget: float | None,
    fix_target: str | None = None,
    *,
    analyze: bool = False,
    dashboard: bool = False,
    report_changes: bool = False,
    omitted: tuple[str, ...] = (),
) -> int:
    recovered_targets: set[str] = set()
    prior = (
        baseline_paths(
            rows,
            baseline,
            fix_target,
            recoveries=recovered_targets if report_changes else None,
            omitted=omitted,
        )
        if baseline
        else {}
    )
    if fix_target is not None:
        recovered_targets.add(fix_target)
    print(folder / "batch.json")
    if omitted:
        print(f"Focused run, scenarios omitted = {len(omitted)}")
    attempts: list[Row] = []
    for row in rows:
        reference: Row | None = None
        comparing = bool(baseline and row["name"] not in recovered_targets)
        for index in range(row["repeat"]):
            trial = folder / f"attempt-{len(attempts) + 1:04d}"
            trial.mkdir()
            attempt: Row = {
                "name": row["name"],
                "attempt": index + 1,
                "status": "error",
                "directory": trial.name,
            }
            attempts.append(attempt)
            if row.get("scene_checks"):
                attempt["scene_reference"] = row["scene_checks"]
            if row.get("review_goal"):
                attempt["review_goal"] = row["review_goal"]
            try:
                with (
                    (trial / "runner.txt").open("w", encoding="utf-8") as output,
                    contextlib.redirect_stdout(output),
                    contextlib.redirect_stderr(output),
                ):
                    rc = run_title.main([*row["argv"], "--exe", str(exe), "--out", str(trial)])
                paths = list(trial.glob("*/summary.json"))
                if len(paths) != 1:
                    raise ValueError("runner failed or did not produce exactly one summary")
                run = compare_runs.load(paths[0])
                if rc and not (rc == 2 and run.get("recording_error")):
                    raise ValueError(f"runner failed with code {rc}")
                if error := run.get("recording_error"):
                    attempt["replay_issue"] = error
                if row.get("present"):
                    attempt["presents"] = present_progress.metrics(run)
                    unavailable, stalled = present_progress.check(run)
                    if unavailable or stalled:
                        attempt["present_issue"] = unavailable or stalled
                if issue := compare_runs.replay_issue(run):
                    attempt["replay_issue"] = issue
                if reason := run["log"].get("silent_audio"):
                    attempt["silent_audio"] = reason
                if "trace" in run:
                    attempt["trace"] = run["trace"]
                if row.get("visual_min_mean_rgb") and not visual_frames.issues(
                    run, allow_solid=True
                ):
                    attempt["mean_rgb"] = [item["mean_rgb"] for item in run["visual_frames"]]
                    attempt["dim_frames"] = visual_frames.dim_frames(row, run)
                if row.get("audio"):
                    missing, failures = audio_regression.check(run)
                    attempt["audio_issues"] = missing + failures
                    attempt["audio"] = {
                        k: run["audio"].get(k)
                        for k in (
                            "active_seconds",
                            "present_seconds",
                            "first_active_present_second",
                            "longest_quiet_present_seconds",
                            "peak_db",
                        )
                    }
                    attempt["audio"]["underruns"] = (
                        run.get("trace", {}).get("counts", {}).get("audio_underrun", 0)
                        if run.get("trace", {}).get("status") == "ok"
                        else None
                    )
                attempt.update(
                    summary=str(paths[0].relative_to(folder)),
                    outcome=compare_runs.outcome(run),
                    timing=compare_runs.timing(run),
                    status=assess(row, run, allow_solid=comparing),
                )
                if "scenes" in run:
                    attempt["scenes"] = run["scenes"]
                if "timed_input" in row and attempt["status"] == "pass":
                    try:
                        recorded_input(
                            run,
                            row["name"],
                            Path(row["argv"][0]),
                            row["timed_input"],
                            run["settings"]["seconds"],
                        )
                    except ValueError as exc:
                        attempt["status"] = "inconclusive"
                        attempt["replay_issue"] = str(exc)
                if "visual_frames" in run:
                    attempt["visual_frames"] = [
                        r["path"]
                        for r in run["visual_frames"]
                        if "path" in r and not r.get("error")
                    ]
                    issues = visual_frames.issues(run, allow_solid=comparing)
                    if issues:
                        attempt["visual_issues"] = issues
                    elif attempt["status"] == "pass" and not comparing:
                        if reference is None:
                            reference = run
                        elif diff := visual_frames.first_change(reference, run):
                            attempt["status"] = "inconclusive"
                            attempt["visual_issues"] = [
                                f"unstable reference at frame {diff['frame']}"
                            ]
                if baseline:
                    old = compare_runs.load(prior[row["name"], index + 1])
                    if row["name"] in recovered_targets:
                        result = compare_fix(row, old, run, attempt["status"])
                    else:
                        result = compare_runs.compare(
                            old, run, budget if row["performance"] else None
                        )
                        # A crash can prevent a later checkpoint, capture or controller
                        # poll. Preserve the failure even if those comparisons are incomplete.
                        outcome = attempt["outcome"]
                        if (
                            attempt["status"] == "fail"
                            and (
                                outcome == "fatal"
                                or outcome.startswith("guest error")
                                or "present_stall" in result["changes"]
                            )
                            and not compare_runs.input_mismatches(old, run)
                            and assess(row, old) == "pass"
                        ):
                            result["confirmed_failure"] = result["changes"].get(
                                "present_stall", outcome
                            )
                    attempt["comparison"] = result
                    if dashboard and (diff := result.get("changes", {}).get("visual")):
                        compat_dashboard.compare_images(trial, old, run, diff["frame"])
                        attempt["image_comparison"] = "compare.html"
                    if attempt["status"] == "pass" and result["verdict"] not in ("match", "fixed"):
                        attempt["status"] = result["verdict"]
                if attempt["status"] not in {"pass", "observed"}:
                    attempt["issue_kind"] = issue_kind(row, run, attempt)
                if analyze or dashboard:
                    report = diagnose.diagnose(paths[0].parent, run, Path(row["argv"][0]))
                    if dashboard:
                        draw_inspector.attach(paths[0].parent, report["gpu"])
                        compat_dashboard.write_shots(paths[0].parent, run)
                    paths[0].with_name("diagnosis.json").write_text(
                        json.dumps(report, indent=2) + "\n", encoding="utf-8"
                    )
                    attempt["diagnosis"] = compat_dashboard.details(run, report)
            except (OSError, ValueError, TypeError, KeyError, SystemExit) as exc:
                attempt.update(status="error", error=str(exc), issue_kind="Runner error")
            label = attempt["status"]
            if attempt.get("comparison", {}).get("verdict") == "fixed":
                label = "fixed"
            detail = (
                attempt.get("error") or attempt.get("replay_issue") or attempt.get("outcome", "")
            )
            print(f"{row['name']} #{index + 1}: {label} {detail}")
            batch: Row = {
                "schema_version": 1,
                "attempts": attempts,
                "scenarios": aggregate(attempts),
            }
            if omitted:
                batch["omitted_scenarios"] = omitted
            (folder / "batch.json").write_text(
                json.dumps(batch, indent=2) + "\n",
                encoding="utf-8",
            )
    if dashboard:
        compat_dashboard.write(folder, batch)
        print(folder / "dashboard.html")
    if baseline:
        for name, group in batch["scenarios"].items():
            print(f"{name} · {group['change']}")
    statuses = {r["status"] for r in attempts}
    if "error" in statuses:
        return 2
    if statuses & {"fail", "different"}:
        return 1
    return 0 if statuses == {"pass"} else 2


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("plan", type=Path)
    ap.add_argument("--out", type=Path, default=Path(__file__).parent / "run")
    ap.add_argument("--exe", type=Path)
    ap.add_argument(
        "--only", action="append", metavar="NAME", help="select an exact scenario name (repeatable)"
    )
    preview = ap.add_mutually_exclusive_group()
    preview.add_argument("--dry-run", action="store_true")
    preview.add_argument(
        "--list", action="store_true", help="list scheduled attempts and deadlines without assets"
    )
    controller = ap.add_mutually_exclusive_group()
    controller.add_argument(
        "--swap-input",
        action="store_true",
        help="schedule timed input by swapchain presentations at 60 Hz",
    )
    controller.add_argument(
        "--record-input",
        action="store_true",
        help="record one unprofiled run per timed performance scenario",
    )
    controller.add_argument(
        "--replay-input",
        type=Path,
        metavar="BATCH",
        help="replay recorded controller reads from the recording batch.json",
    )
    ap.add_argument("--diagnose", action="store_true", help="save diagnosis.json with each run")
    ap.add_argument(
        "--dashboard", action="store_true", help="diagnose and save an offline dashboard"
    )
    comparison = ap.add_mutually_exclusive_group()
    comparison.add_argument("--baseline", type=Path, help="previous batch.json")
    comparison.add_argument(
        "--report-against",
        type=Path,
        help="report changes against a batch including reproducible failures",
    )
    ap.add_argument(
        "--fix-target",
        metavar="NAME",
        help="require this failing baseline scenario to pass and all others to match",
    )
    ap.add_argument("--max-slowdown", type=float, metavar="PERCENT")
    args = ap.parse_args()
    try:
        plan = read_plan(args.plan.resolve(), args.only)
        if args.list:
            attempts = 0
            seconds = 0.0
            for entry in plan.entries:
                repeat = 1 if args.record_input else entry["repeat"]
                attempts += repeat
                seconds += repeat * entry["seconds"]
                print(f"{entry['name']}  {repeat} x {entry['seconds']:g}s")
            print(
                f"Attempts = {attempts}, scheduled = {seconds:g}s, "
                f"scenarios omitted = {len(plan.omitted)}"
            )
            return 0
        rows = scenarios(
            plan,
            record_input=args.record_input,
            replay_input=args.replay_input,
            swap_input=args.swap_input,
        )
        if args.report_against:
            if args.fix_target:
                raise ValueError("use --fix-target only with --baseline")
            args.baseline = args.report_against
            args.dashboard = True
        if args.fix_target is not None:
            target = next((r for r in rows if r["name"] == args.fix_target), None)
            if not args.baseline or not target or len(rows) < 2:
                raise ValueError("--fix-target needs a baseline, a named scenario and a control")
            if not target["checkpoints"] or target["performance"]:
                raise ValueError("use a functional fix target with explicit checkpoints")
        exe = args.exe or tool_config.config_path_value(
            tool_config.load_config(), "emulator", "cxbx", "exe", required=True
        )
        if not exe or not exe.is_file():
            raise ValueError("missing emulator executable")
        budget = args.max_slowdown
        if budget is not None and (
            not args.baseline
            or not any(r["performance"] for r in rows)
            or not math.isfinite(budget)
            or budget < 0
        ):
            raise ValueError(
                "a nonnegative slowdown budget requires a baseline and performance scenario"
            )
        if args.dry_run:
            if args.baseline:
                baseline_paths(
                    rows,
                    args.baseline,
                    args.fix_target,
                    recoveries=set() if args.report_against else None,
                    omitted=plan.omitted,
                )
            root = tool_config.repo_root()
            sdk_env = os.environ.get("CXBX_XDK_ROOT") or os.environ.get("CXBX_XDK")
            sdk = (
                Path(sdk_env)
                if sdk_env
                else tool_config.config_path_value(
                    tool_config.load_config(required=False), "xdkaudit", "xdk_root"
                )
            )
            for row in rows:
                image = Image(Path(row["argv"][0]))
                row["identity"] = run_title.provenance(root, image.path, exe)
            capabilities = {
                "runtime_dll": exe.with_name("Cxbx.dll").is_file(),
                "sdk_libraries": bool(sdk and (sdk / "xbox/lib").is_dir()),
                "capstone": importlib.util.find_spec("capstone") is not None,
                "symbol_oracle": (
                    root / "build-xsdb/projects/cli/Release/XbSymbolDatabaseCLI.exe"
                ).is_file(),
            }
            preview_data: Row = {"exe": str(exe), "capabilities": capabilities, "scenarios": rows}
            if plan.omitted:
                preview_data["omitted_scenarios"] = plan.omitted
            print(json.dumps(preview_data, indent=2))
            return 0
        args.out.mkdir(parents=True, exist_ok=True)
        folder = Path(tempfile.mkdtemp(prefix="batch-", dir=args.out))
        return execute(
            rows,
            folder,
            exe.resolve(),
            args.baseline,
            budget,
            args.fix_target,
            analyze=args.diagnose,
            dashboard=args.dashboard,
            report_changes=bool(args.report_against),
            omitted=plan.omitted,
        )
    except (OSError, ValueError, KeyError, AttributeError, TypeError) as exc:
        print(f"compatibility: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
