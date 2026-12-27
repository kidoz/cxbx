# SPDX-License-Identifier: MIT
"""Bounded correlation and capture control checks for trace reports."""

from collections import Counter
from collections.abc import Callable
from typing import Any

import tracegrammar

type Row = dict[str, Any]
TRIGGERS = {"audio_starved": "audio", "failed_hresult": "d3d", "nv2a_method": "nv2a"}
MAX_PENDING = 8192


class CaptureWindow:
    def __init__(self) -> None:
        self.details: Row = {}
        self.hit: Row | None = None

    def control(self, key: str, record: Row, events: int, warn: Callable[[str], None]) -> None:
        values = record["values"]
        state = self.details
        if record["thread_index"] or state.get("ended"):
            warn("unexpected capture control marker")
            return
        if key == "capture_armed":
            reason = tracegrammar.VALUE_SETS["capture_reason"]["values"].get(values[0])
            if state or events or reason not in TRIGGERS:
                warn("invalid capture start")
                return
            state.update(reason=reason, before=values[1], after=values[2], ended=False)
        elif not state:
            warn("missing capture start")
        elif key == "capture_hit":
            if (
                "position" in state
                or events > state["before"]
                or tracegrammar.VALUE_SETS["capture_reason"]["values"].get(values[0])
                != state["reason"]
            ):
                warn("invalid capture trigger")
                return
            state.update(position=events + 1, tick=str(record["tick"]))
        elif key == "capture_end":
            state.update(ended=True, following=values[0])
            if (
                events != state.get("position", 0) + values[0]
                or values[0] > state["after"]
                or (not self.hit and events)
            ):
                warn("capture length mismatch")

    def observe(self, record: Row, key: str, position: int, warn: Callable[[str], None]) -> None:
        state = self.details
        if state.get("ended"):
            warn("event after end of capture")
        if state.get("position") == position:
            reason = state["reason"]
            failed = key == "d3d_return" and record["values"][2] & 0x80000000
            if (reason != key and not (reason == "failed_hresult" and failed)) or str(
                record["tick"]
            ) != state["tick"]:
                warn("trigger does not match the recorded event")
            self.hit = record


class Lifetimes:
    """Pair waits on their producer. Audio callbacks can drain before submissions."""

    def __init__(self) -> None:
        self.waits: dict[tuple[int, int], Row] = {}
        self.single: dict[int, dict[int, str]] = {}
        self.audio: dict[tuple[int, int], Row] = {}
        self.stream_changes: list[tuple[int, int, bool]] = []
        self.audio_gaps: list[tuple[int, int, int | None]] = []
        self.stream_overflow = False
        self.totals: Counter[str] = Counter()
        self.notable: dict[str, Row] = {}
        self.durations: dict[str, Counter[str]] = {}

    def measure(self, key: str, ticks: int) -> None:
        stats = self.durations.setdefault(key, Counter())
        stats["count"] += 1
        stats["total"] += ticks
        stats["max"] = max(stats["max"], ticks)

    def observe(self, record: Row, key: str) -> None:
        slot = record["thread_index"]
        values = record["values"]
        # The writer flushes per-thread buffers independently. Correlate
        # empty queues and first packets by stream and capture clock.
        if key == "audio_underrun" or (key == "audio_submit" and values[3] == 1):
            if len(self.stream_changes) < MAX_PENDING:
                self.stream_changes.append((values[0], record["tick"], key == "audio_submit"))
            else:
                self.stream_overflow = True
        if key == "wait_begin":
            identity = (slot, record["lseq"] & 0xFFFFFFFF)
            if identity in self.waits or len(self.waits) >= MAX_PENDING:
                self.totals["wait_untracked"] += 1
            else:
                self.waits[identity] = record
                kinds = tracegrammar.VALUE_SETS["wait_kind"]["values"]
                if kinds.get(values[0]) == "single":
                    mode = tracegrammar.VALUE_SETS["wait_mode"]["values"].get(values[1], "unknown")
                    self.single.setdefault(slot, {})[identity[1]] = mode
        elif key == "wait_object":
            start = self.waits.get((slot, values[0]))
            if start is not None:
                objects = start.setdefault("objects", [])
                if len(objects) < 64:
                    objects.append(dict(index=values[1], type=values[2], address=values[3]))
        elif key in ("sync_wait_timeout", "sync_wait_satisfied"):
            # The existing elapsed-ms marker precedes wait_end. APCs can nest
            # calls on the same thread, so use the innermost active single wait.
            if active := self.single.get(slot):
                record["mode"] = active[next(reversed(active))]
        elif key == "wait_end":
            if slot in self.single:
                self.single[slot].pop(values[0], None)
            start = self.waits.pop((slot, values[0]), None)
            if not start:
                self.totals["wait_end_only"] += 1
                return
            mode = tracegrammar.VALUE_SETS["wait_mode"]["values"].get(start["values"][1], "unknown")
            result = tracegrammar.VALUE_SETS["wait_result"]["values"].get(values[1], "unknown")
            record["mode"] = mode
            self.totals[f"{mode}_{result}"] += 1
            if record["tick"] >= start["tick"]:
                record["duration_ticks"] = record["tick"] - start["tick"]
                self.measure("wait_" + mode, record["duration_ticks"])
            if result == "fallback" or (result == "timeout" and mode != "poll"):
                self.notable.setdefault("wait " + result, record)
        elif key in ("audio_submit", "audio_finish"):
            identity = (values[0], values[1])
            other = self.audio.pop(identity, None)
            if other is None:
                if len(self.audio) >= MAX_PENDING:
                    self.totals["packet_untracked"] += 1
                else:
                    self.audio[identity] = record
                return
            if other["event_id"] == record["event_id"] or other["values"][2] != values[2]:
                self.totals["packet_conflict"] += 1
                return
            start, end = (record, other) if key == "audio_submit" else (other, record)
            status = end["values"][3]
            label = {0: "completed", 0x80004004: "flushed"}.get(status, "failed")
            self.totals["packet_" + label] += 1
            if end["tick"] >= start["tick"]:
                end["duration_ticks"] = end["tick"] - start["tick"]
                self.measure("packet_" + label, end["duration_ticks"])
            if label == "failed":
                self.notable.setdefault("packet failure", end)

    def finish(self) -> None:
        if self.stream_overflow:
            self.totals["audio_refills_untracked"] += 1
        else:
            pending: dict[int, int] = {}
            gaps: list[tuple[int, int, int | None]] = []
            for stream, tick, submitted in sorted(self.stream_changes):
                if not submitted:
                    if stream in pending:
                        self.totals["audio_unpaired_drain"] += 1
                        gaps.append((pending[stream], stream, None))
                    pending[stream] = tick
                elif stream in pending:
                    start = pending.pop(stream)
                    gaps.append((start, stream, tick - start))
                    self.measure("audio_refill", tick - start)
                    self.totals["audio_refilled"] += 1
            if pending:
                self.totals["audio_no_refill_observed"] += len(pending)
            gaps.extend((tick, stream, None) for stream, tick in pending.items())
            self.audio_gaps = sorted(gaps, key=lambda gap: gap[:2])[:32]
        if self.waits:
            self.totals["wait_begin_only"] = len(self.waits)
            self.notable["wait without end"] = min(self.waits.values(), key=lambda r: r["tick"])
        for packet in self.audio.values():
            key = packet["event"]["key"]
            self.totals[key + "_only"] += 1
            self.notable.setdefault(key + " without partner", packet)
