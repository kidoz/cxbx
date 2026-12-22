#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare title runs offline, with optional timing budgets and git bisect exit codes."""

import argparse
import json
import math
import statistics
import sys
from pathlib import Path
from typing import Any

import audio_regression
import present_progress
import run_title
import visual_frames

type Report = dict[str, Any]


def load(path: Path) -> Report:
    path = path / "summary.json" if path.is_dir() else path
    info = json.loads(path.read_bytes())
    if (
        not isinstance(info, dict)
        or info.get("schema_version") != 1
        or not isinstance(info.get("log"), dict)
    ):
        raise ValueError(f"{path}: expected title summary schema 1")
    if "batch_exit" not in info["log"] and path.with_name("run.log").is_file():
        info["log"] = run_title.summarize_log(path.with_name("run.log"))
    visual_frames.verify(path.parent, info)
    return info


def outcome(run: Report) -> str:
    log = run["log"]
    if log.get("launch_error"):
        return "launch failed"
    code = log.get("batch_exit")
    if code:
        return f"guest error 0x{code:08X}"
    fatal = log.get("fatal_messages", [])
    reboot = code == 0 and fatal == ["Xbe has rebooted : HalReturnToFirmware(2)"]
    if fatal and not reboot:
        return "fatal"
    if run.get("missed_deadline"):
        return "deadline" if run.get("guest_found") or log.get("guest_started") else "unknown"
    if reboot:
        return "reboot"
    if run.get("launcher_exit"):
        return "launcher error"
    if code == 0:
        return "clean exit"
    if run.get("stop_reason") in ("deadline", "visible") and (
        run.get("guest_found") or log.get("guest_started")
    ):
        return str(run["stop_reason"])
    return "unknown"


def timing(run: Report) -> Report:
    windows = run["log"].get("frame_windows_ms", [])
    raw = (run.get("frame_profile") or {}).get("scanout_windows_ms", [])
    if not windows and not raw:
        return {}
    fields: tuple[str, ...] = ("frame", "cpu_draw", "replay", "apply", "other")
    result: Report = {"windows": len(windows)}
    if not windows:
        windows = [{"frame": value} for value in raw]
        fields = ("frame",)
        result = {"windows": len(windows), "source": "scanout"}
    for k in fields:
        values = sorted(float(w[k]) for w in windows)
        if not all(map(math.isfinite, values)) or (k == "frame" and values[0] <= 0):
            raise ValueError("invalid frame window")
        result[k] = {
            "median": statistics.median(values),
            "p95": values[math.ceil(0.95 * len(values)) - 1],
        }
    return result


def shot(run: Report) -> Report | None:
    path = run.get("representative_shot")
    for frame in run.get("shots", []):
        if path and frame.get("path") == path:
            return {
                k: frame.get(k)
                for k in ("path", "source", "sampled_colors", "nonblack_fraction", "at_seconds")
            }
    return None


def input_mismatches(a: Report, b: Report) -> list[str]:
    """Check that the two builds ran the same scenario, independent of progress."""
    pa, pb = a.get("provenance", {}), b.get("provenance", {})
    reasons = []
    if not pa.get("xbe") or pa.get("xbe") != pb.get("xbe"):
        reasons.append("missing or different XBE hash")
    if not all(p.get("exe") and p.get("dll") for p in (pa, pb)):
        reasons.append("missing emulator identity")
    for field in (
        "settings",
        "profile",
        "scenario",
        "environment_overrides",
        "title_profile",
        "profile_environment",
    ):
        if a.get(field) != b.get(field) or (field == "settings" and not a.get(field)):
            reasons.append(f"missing or different {field}")
    if a.get("settings", {}).get("options", {}).get("CXBX_INPUT_SWAP_SEQUENCE"):
        if a["log"].get("swap_origin") != b["log"].get("swap_origin"):
            reasons.append("different first controller read presentation")
    return reasons


def has_crc_range(run: Report) -> bool:
    bounds = run.get("settings", {}).get("crc_range")
    if bounds is None:
        return True
    if (
        not isinstance(bounds, list)
        or len(bounds) != 2
        or any(type(n) is not int for n in bounds)
        or not 0 <= bounds[0] <= bounds[1] <= 0xFFFFFFFF
    ):
        raise ValueError("invalid CRC frame range")
    first, last = map(int, bounds)
    seen = {c["frame"] for c in run["log"].get("nv2a_crc", []) if first <= c["frame"] <= last}
    return len(seen) == last - first + 1


def replay_issue(run: Report) -> str | None:
    """Verify both the poll schedule and the pad values delivered to the guest."""
    settings = run.get("settings", {})
    options = settings.get("options", {})
    swaps = options.get("CXBX_INPUT_SWAP_SEQUENCE")
    polls = options.get("CXBX_INPUT_POLL_SEQUENCE")
    if swaps and polls:
        return "ambiguous controller replay"
    replay = swaps or polls
    if not replay:
        return "missing controller sequence" if settings.get("verify_pad") else None
    expected_polls = []
    transitions: list[list[int]] = []
    log = run["log"]
    events = log.get("input_swaps", [])
    if swaps:
        if not settings.get("verify_pad") or not isinstance(events, list):
            return "incomplete swap replay"
        if len(events) > len(replay.split(";")):
            return "extra swap input events"
        if "swap_origin" in log:
            origin = log["swap_origin"]
            if type(origin) is not int or not 0 <= origin <= 0xFFFFFFFF:
                return "invalid swap origin"
    previous = -1
    for index, item in enumerate(replay.split(";")):
        position, _, values = item.partition("@")
        poll = int(position)
        if swaps:
            expected = f"expected controller state {index} at swap {poll}"
            if index >= len(events):
                return f"incomplete swap replay, {expected}"
            event = events[index]
            if (
                not isinstance(event, list)
                or len(event) != 3
                or any(type(v) is not int for v in event)
            ):
                return expected
            if event[:2] != [index, poll]:
                observed = f"observed state {event[0]} at swap {event[1]} on poll {event[2]}"
                prior = log.get("swap_previous", [])
                if (
                    isinstance(prior, list)
                    and len(prior) == len(events)
                    and type(prior[index]) is int
                ):
                    if 0 <= prior[index] < poll < event[1]:
                        observed += (
                            f" (no reads at swaps {prior[index] + 1} through {event[1] - 1})"
                        )
                return f"{expected}, {observed}"
            poll = event[2]
            if poll <= previous or (index == 0 and poll != 0):
                return "unordered swap replay"
            previous = poll
        else:
            expected_polls.append([index, poll])
        state = [int(value, 0) for value in values.split(",")]
        state += [0] * (13 - len(state))
        if not transitions or transitions[-1][1:] != state:
            transitions.append([poll, *state])
    if not swaps and log.get("input_polls") != expected_polls:
        return "incomplete controller replay"
    if settings.get("verify_pad") and (
        log.get("pad_overflow") or log.get("recorded_pad") != transitions
    ):
        return "controller states differ from replay"
    return None


def compare(a: Report, b: Report, budget: float | None = None) -> Report:
    if budget is not None and (not math.isfinite(budget) or budget < 0):
        raise ValueError("slowdown budget must be finite and nonnegative")
    la, lb = a["log"], b["log"]
    pa, pb = a.get("provenance", {}), b.get("provenance", {})
    reasons = input_mismatches(a, b)
    changes: Report = {}
    present_progress.compare(a, b, changes, reasons)
    for run in (a, b):
        missing, failures = audio_regression.check(run)
        reasons.extend(missing)
        if failures:
            if run is a:
                reasons.append("baseline failed audio checks")
            else:
                changes["audio"] = failures
    selected = a.get("settings", {}).get("visual_frames")
    if (
        selected
        and selected == b.get("settings", {}).get("visual_frames")
        and a["settings"].get("visual_tolerance") == b["settings"].get("visual_tolerance")
    ):
        issues = visual_frames.issues(a) + visual_frames.issues(b, allow_solid=True)
        reasons.extend(issues)
        if not issues and (diff := visual_frames.first_change(a, b)):
            changes["visual"] = diff
    states = [outcome(a), outcome(b)]
    if "unknown" in states:
        reasons.append("unknown exit or stop reason")
    if any(s in ("launch failed", "launcher error") for s in states):
        reasons.append("launcher failure")
    if states[0] != states[1]:
        changes["outcome"] = states
    expected = a.get("settings", {}).get("checkpoints", [])
    first_missing = next(
        (m for i, m in enumerate(expected) if i >= len(lb.get("checkpoints", []))), None
    )
    if expected != la.get("checkpoints", []):
        reasons.append("baseline missed a checkpoint")
    for run in (a, b):
        settings = run.get("settings", {})
        if issue := replay_issue(run):
            reasons.append(issue)
        if not has_crc_range(run):
            reasons.append("incomplete CRC frame range")
        if settings.get("capture_frame") is not None and not (
            run.get("pushbuffer_capture") or {}
        ).get("complete"):
            reasons.append("incomplete pushbuffer capture")
        if settings.get("shots") and not shot(run):
            reasons.append("no representative shot")
        if settings.get("audio_levels") and not run.get("audio", {}).get("recorded"):
            reasons.append("missing audio capture")
    for key in (
        "guest_started",
        "launch_error",
        "input_active",
        "native_d3d",
        "checkpoints",
        "fatal_messages",
        "overlay_visible",
    ):
        if la.get(key) != lb.get(key):
            changes[key] = [la.get(key), lb.get(key)]
    # MSVC's legacy thread-name notification can arrive during driver
    # startup. Keep the raw counts and all fatal outcomes in the evidence.
    exceptions = [
        {
            code: count
            for code, count in (log.get("exception_codes") or {}).items()
            if code.upper() != "406D1388"
        }
        for log in (la, lb)
    ]
    if exceptions[0] != exceptions[1]:
        changes["exception_codes"] = exceptions
    frames = []
    for run in (a, b):
        log = run["log"]
        bounds = run.get("settings", {}).get("crc_range")
        crcs: dict[int, list[tuple[int, int, str]]] = {}
        for c in log.get("nv2a_crc", []):
            if bounds and not bounds[0] <= c["frame"] <= bounds[1]:
                continue
            crcs.setdefault(int(c["frame"]), []).append((c["width"], c["height"], c["crc32"]))
        frames.append((crcs, {int(k): v for k, v in log.get("nv2a_draws_per_frame", {}).items()}))
    for k, name in enumerate(("crc", "draws")):
        left, right = frames[0][k], frames[1][k]
        shared = sorted(left.keys() & right.keys())
        if (left or right) and not shared:
            reasons.append(f"no aligned {name} frames")
        for frame in shared:
            if left[frame] != right[frame]:
                changes[name] = {"frame": frame, "baseline": left[frame], "candidate": right[frame]}
                break
        if left.keys() != right.keys() and name not in changes and (left or right):
            reasons.append(f"partial {name} overlap")
    metrics = [timing(a), timing(b)]
    if budget is not None:
        if not pa.get("host") or pa["host"] != pb.get("host"):
            reasons.append("missing or different timing host")
        if min(t.get("windows", 0) for t in metrics) < 3:
            reasons.append("need at least three 128-frame windows per run")
        elif metrics[0].get("source") != metrics[1].get("source"):
            reasons.append("different frame timing sources")
        else:
            for stat in ("median", "p95"):
                x, y = [t["frame"][stat] for t in metrics]
                if y > x * (1 + budget / 100):
                    changes[stat + "_slowdown_percent"] = round(100 * (y / x - 1), 3)
    if (
        not (
            la.get("checkpoints")
            or selected
            or a.get("settings", {}).get("present")
            or la.get("nv2a_crc")
            or la.get("nv2a_draws_per_frame")
            or budget is not None
        )
        and not changes
    ):
        reasons.append("no shared progress evidence")
    return {
        "verdict": "inconclusive" if reasons else "different" if changes else "match",
        "reasons": list(dict.fromkeys(reasons)),
        "first_missing_checkpoint": first_missing,
        "outcomes": states,
        "changes": changes,
        "first_frame": min(
            (changes[k]["frame"] for k in ("crc", "draws", "visual") if k in changes), default=None
        ),
        "timing_ms_per_frame": metrics,
        "provenance": [pa, pb],
        "shots": [shot(r) for r in (a, b)],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("baseline", type=Path)
    ap.add_argument("candidate", type=Path)
    ap.add_argument("--max-slowdown", type=float, metavar="PERCENT")
    ap.add_argument(
        "--bisect", action="store_true", help="skip invalid or inconclusive pairs with 125"
    )
    args = ap.parse_args()
    skip = 125 if args.bisect else 2
    try:
        report = compare(load(args.baseline), load(args.candidate), args.max_slowdown)
        print(json.dumps(report, indent=2, allow_nan=False))
        return {"match": 0, "different": 1, "inconclusive": skip}[report["verdict"]]
    except (OSError, ValueError, TypeError, KeyError, AttributeError) as e:
        print(f"compare_runs: {e}", file=sys.stderr)
        return skip


if __name__ == "__main__":
    sys.exit(main())
