# SPDX-License-Identifier: MIT
"""Functional checks on loopback levels, reference tones and emulator audio events."""

import hashlib
import math
import tomllib
from pathlib import Path
from typing import Any

import audio_level

type Row = dict[str, Any]


def tones(path: Path) -> tuple[str, list[audio_level.ToneExpectation]]:
    data = path.read_bytes()
    expected = audio_level.parse_tone_expectations(
        tomllib.loads(data.decode("utf-8-sig")).get("audio_tone", [])
    )
    if not expected:
        raise ValueError(f"{path}: missing [[audio_tone]] expectations")
    return hashlib.sha256(data).hexdigest(), expected


def validate(policy: Row) -> None:
    if (
        not isinstance(policy, dict)
        or not policy
        or policy.keys()
        - {
            "min_active_seconds",
            "min_present_seconds",
            "max_quiet_present_seconds",
            "max_peak_db",
            "max_underruns",
            "tones",
        }
    ):
        raise ValueError("invalid audio checks")
    if "max_quiet_present_seconds" in policy and "min_present_seconds" not in policy:
        raise ValueError("max_quiet_present_seconds requires min_present_seconds")
    for key, value in policy.items():
        if key == "tones":
            if not isinstance(value, str) or not value:
                raise ValueError("expected audio tone file")
        elif key == "max_peak_db":
            if type(value) not in (float, int) or not math.isfinite(value) or value > 0:
                raise ValueError("max_peak_db must be finite and at most zero")
        elif type(value) is not int or value < (1 if key.startswith("min_") else 0):
            raise ValueError(f"invalid {key}")


def presentation_activity(audio: Row, log: Row) -> Row | None:
    """Count complete guest capture seconds with both sound and presentation progress."""
    progress = log.get("presents", {})
    seconds = log.get("audio_present_bins")
    levels = audio.get("second_levels")
    duration = audio.get("duration_seconds")
    if (
        not isinstance(progress, dict)
        or not progress
        or progress.get("invalid")
        or not isinstance(seconds, list)
        or not all(type(s) is int and s >= 0 for s in seconds)
        or not isinstance(levels, list)
        or not levels
        or isinstance(duration, bool)
        or not isinstance(duration, (int, float))
        or not math.isfinite(duration)
        or duration <= 0
        or len(levels) < int(duration)
    ):
        return None
    samples = set(seconds)
    count = gap = longest = 0
    first = None
    for index, row in enumerate(levels[: int(duration)]):
        if not isinstance(row, dict) or row.get("second") != index:
            return None
        level = row.get("rms_db")
        if (
            isinstance(level, bool)
            or not isinstance(level, (int, float))
            or not math.isfinite(level)
        ):
            return None
        if index not in samples:
            gap = 0
        elif level >= audio_level.DEFAULT_THRESHOLD_DB:
            if first is None:
                first = index
            count += 1
            gap = 0
        elif first is not None:
            gap += 1
            longest = max(longest, gap)
    return {
        "present_seconds": count,
        "first_active_present_second": first,
        "longest_quiet_present_seconds": longest if first is not None else None,
    }


def check(run: Row) -> tuple[list[str], list[str]]:
    """Keep unavailable evidence separate from actual failures."""
    policy = run.get("settings", {}).get("audio_checks")
    if policy is None:
        return [], []
    validate(policy)
    missing: list[str] = []
    failures: list[str] = []
    audio = run.get("audio", {})
    if "max_underruns" in policy:
        trace = run.get("trace", {})
        counts = trace.get("counts", {})
        if (
            trace.get("status") != "ok"
            or trace.get("dropped") != 0
            or not any(name.startswith("audio_") and n > 0 for name, n in counts.items())
        ):
            missing.append("missing or incomplete audio trace")
        elif counts.get("audio_underrun", 0) > policy["max_underruns"]:
            failures.append(
                f"audio underruns {counts['audio_underrun']} > {policy['max_underruns']}"
            )
    if policy.keys() - {"max_underruns"}:
        if silent := run.get("log", {}).get("silent_audio"):
            missing.append(silent)
            return missing, failures
        if not audio.get("recorded") or not audio.get("duration_seconds"):
            missing.append(audio.get("error") or "missing audio capture")
            return missing, failures
        for key, field in (("min_active_seconds", "active_seconds"), ("max_peak_db", "peak_db")):
            if key not in policy:
                continue
            actual = audio.get(field)
            if type(actual) not in (int, float) or not math.isfinite(actual):
                missing.append(f"missing audio {field}")
            elif actual < policy[key] if key.startswith("min") else actual > policy[key]:
                failures.append(f"audio {field} was {actual}, {key} is {policy[key]}")
        if "min_present_seconds" in policy:
            activity = presentation_activity(audio, run.get("log", {}))
            if run["settings"].get("audio_source") != "process" or activity is None:
                missing.append("missing synchronized process audio and presentation samples")
            elif (overlap := activity["present_seconds"]) < policy["min_present_seconds"]:
                failures.append(
                    f"audio during presentation {overlap} s < {policy['min_present_seconds']} s"
                )
            elif "max_quiet_present_seconds" in policy:
                longest = activity["longest_quiet_present_seconds"]
                if longest > policy["max_quiet_present_seconds"]:
                    failures.append(f"quiet during presentation for {longest} s")
        if "tones" in policy:
            if not audio.get("tone_checks"):
                missing.append("missing tone checks")
            else:
                failures.extend(line for line in audio["tone_checks"] if not line.endswith("PASS"))
    return missing, failures
