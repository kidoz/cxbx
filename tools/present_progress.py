# SPDX-License-Identifier: MIT
"""Progress checks for both HLE and raw frame presentation."""

import ctypes
import math
import re
from pathlib import Path
from typing import Any

type Row = dict[str, Any]
SAMPLE = re.compile(r"VULKAN\| progress count=(\d+) tick_ms=(\d+) longest_ms=(\d+)")


def tick_ms() -> int:
    # Match the guest presenter's epoch even if Python uses a performance counter.
    clock = ctypes.WinDLL("kernel32").GetTickCount64
    clock.restype = ctypes.c_ulonglong
    return int(clock())


def capture_stall(log: Path, now: int, limit: float) -> Row | None:
    """Save one bounded log snapshot if presentation has stopped reporting."""
    try:
        with log.open("rb") as stream:
            size = stream.seek(0, 2)
            stream.seek(max(0, size - 65536))
            tail = stream.read(65536)
        latest = next(
            (
                match
                for line in reversed(tail.decode("utf-8", "replace").splitlines())
                if (match := SAMPLE.fullmatch(line))
            ),
            None,
        )
        if latest is None:
            return None
        count, tick, _ = map(int, latest.groups())
        # Progress is sampled every 500 ms. Allow the full reporting interval.
        if now - tick <= limit * 1000 + 500:
            return None
        snapshot = log.with_name("stall.log")
        snapshot.write_bytes(tail)
        return {
            "after_present": count,
            "tick_ms": now,
            "last_report_ms": tick,
            "log": snapshot.name,
        }
    except OSError:
        return None


def validate(policy: Row) -> None:
    if (
        not isinstance(policy, dict)
        or not policy
        or policy.keys() - {"max_gap_seconds", "max_slowdown_percent"}
    ):
        raise ValueError("use max_gap_seconds or max_slowdown_percent in present checks")
    for key, value in policy.items():
        if type(value) not in (float, int) or not math.isfinite(value) or value < 0:
            raise ValueError(f"invalid {key}")
        if key == "max_gap_seconds" and value < 1:
            raise ValueError("max_gap_seconds must be at least one second")


def observe(log: Row, line: str) -> None:
    item = log.setdefault("presents", {})
    match = SAMPLE.match(line)
    if not match:
        item["invalid"] = True
        return
    count, tick, gap = map(int, match.groups())
    if "first" not in item:
        item["first"] = tick
        if count != 1 or gap != 0:
            item["invalid"] = True
    if (
        count <= item.get("count", 0)
        or tick < item.get("last", 0)
        or gap < item.get("gap", 0)
        or gap > tick - item["first"]
    ):
        item["invalid"] = True
    item.update(last=tick, count=count, gap=gap)


def metrics(run: Row) -> Row:
    samples = run["log"].get("presents", {})
    if not samples or samples.get("invalid"):
        return {}
    duration = samples["last"] - samples["first"]
    gap = samples["gap"]
    if run.get("stop_reason") == "deadline":
        end = run.get("end_tick_ms")
        if end is None or end < samples["last"]:
            return {}
        # A present may have occurred just before the next 500 ms report.
        gap = max(gap, end - samples["last"] - 500)
    result: Row = {"count": samples["count"], "gap_seconds": gap / 1000}
    if duration >= 3000 and samples["count"] > 1:
        result["frame_ms"] = duration / (samples["count"] - 1)
    return result


def check(run: Row) -> tuple[str | None, str | None]:
    policy = run.get("settings", {}).get("present")
    if policy is None:
        return None, None
    validate(policy)
    data = metrics(run)
    if not data:
        return "missing or invalid presentation samples", None
    if "max_gap_seconds" in policy and data["gap_seconds"] > policy["max_gap_seconds"]:
        return None, f"presentation stalled for at least {data['gap_seconds']:.2f} s"
    if "max_slowdown_percent" in policy and "frame_ms" not in data:
        return "need three seconds of presentation samples", None
    return None, None


def compare(a: Row, b: Row, changes: Row, reasons: list[str]) -> None:
    policy = a.get("settings", {}).get("present")
    if not policy or policy != b.get("settings", {}).get("present"):
        return
    missing, failure = check(a)
    if missing or failure:
        reasons.append("baseline lacks healthy presentation evidence")
        return
    missing, failure = check(b)
    if failure:
        changes["present_stall"] = failure
    elif missing:
        reasons.append(missing)
    elif "max_slowdown_percent" in policy:
        host = a.get("provenance", {}).get("host")
        if not host or host != b.get("provenance", {}).get("host"):
            reasons.append("missing or different timing host")
            return
        old, new = metrics(a)["frame_ms"], metrics(b)["frame_ms"]
        if new > old * (1 + policy["max_slowdown_percent"] / 100):
            changes["present_slowdown_percent"] = round(100 * (new / old - 1), 2)
