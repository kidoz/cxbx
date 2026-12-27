#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inspect CXBX .evt captures and locate the first change in a producer's event stream."""

import argparse
import heapq
import json
import sys
import time
from collections import Counter, deque
from collections.abc import Iterator
from dataclasses import asdict, dataclass
from itertools import zip_longest
from pathlib import Path
from typing import Any

import trace_analysis
import trace_flight
import trace_sync
import traceevt
import tracegrammar

type Row = dict[str, Any]

PRESETS = {
    "gpu": ("d3d", "mmio", "nv2a"),
    "sound": ("audio", "media", "sync"),
    "audio": ("audio",),
    "waits": ("sync", "d3d"),
}
CHANNELS = sorted(
    key
    for key, channel in tracegrammar.CHANNELS.items()
    if channel["tier"] == "bin" or key == "d3d"
)
EVENTS = {
    event["key"]: event
    for event in tracegrammar.EVENTS.values()
    if event["key"] not in {"thread_attach", "binary_dropped", "sync_start", "sync_complete"}
    and not event["key"].startswith(("continuation_", "capture_"))
}
DEFAULT_LIMIT = 2000


@dataclass(frozen=True)
class Selection:
    thread: int | None = None
    channel: str | None = None
    event: str | None = None


def order(record: Row, threads: dict[int, int]) -> tuple[int, int, int]:
    slot: int = record["thread_index"]
    return record["tick"], threads.get(slot, slot), record["lseq"]


class Scan:
    """Keep capture-wide diagnostics even for a filtered or truncated view."""

    def __init__(
        self, path: Path, selection: Selection, flight: trace_flight.Snapshot | None = None
    ) -> None:
        self.flight = flight
        self.path = path
        self.selection = selection
        self.header: dict[str, int] = {}
        self.threads: dict[int, int] = {}
        self.counts: Counter[str] = Counter()
        self.by_thread: Counter[int] = Counter()
        self.drops: Counter[int] = Counter()
        self.issues: list[str] = []
        self.issue_count = 0
        self.first: int | None = None
        self.last = 0
        self.selected = 0
        self.highlights: dict[str, Row] = {}
        self.calls: dict[int, Row] = {}
        self.lifetimes = trace_analysis.Lifetimes()
        self.window = trace_analysis.CaptureWindow()
        self.sync = trace_sync.History()
        self.pairs = 0
        self.unpaired = 0

    def warn(self, message: str) -> None:
        self.issue_count += 1
        if len(self.issues) < 10:
            self.issues.append(message)

    def note(self, label: str, record: Row) -> None:
        previous = self.highlights.get(label)
        if previous is None or order(record, self.threads) < order(previous, self.threads):
            self.highlights[label] = record

    def observe(self, record: Row, key: str) -> None:
        slot = record["thread_index"]
        if self.flight and key == "exception" and record["tick"] == self.flight.latest_tick:
            self.highlights["latest exception"] = record
        if not (self.flight and slot == 0xFFFF) and key.startswith(
            ("wait_", "audio_", "sync_wait_")
        ):
            self.lifetimes.observe(record, key)
            if key.startswith("sync_wait_") and record.get("mode") == "poll":
                return
        if key in {"exception", "audio_starved", "sync_wait_timeout"}:
            self.note("first " + key, record)
        if key in {"sync_wait_timeout", "sync_wait_satisfied"}:
            longest = self.highlights.get("longest wait")
            if longest is None or record["argument"] > longest["argument"]:
                self.highlights["longest wait"] = record
        if self.flight and slot == 0xFFFF:
            return
        if key in {"nt_begin", "nt_operand", "nt_end", "ke_change", "audio_delivery"}:
            self.sync.observe(record, key)
            if (
                key == "audio_delivery"
                and trace_sync.label("delivery_path", record["values"][2]) == "event_failed"
            ):
                self.note("audio notification failed", record)
        if key == "d3d_call":
            # The current Clear producer has one outstanding call per thread.
            if slot in self.calls:
                self.unpaired += 1
                self.note("unpaired call", self.calls[slot])
            self.calls[slot] = record
        elif key == "d3d_return":
            if record["values"][2] & 0x80000000:
                self.note("first failed HRESULT", record)
            call = self.calls.get(slot)
            if (
                call
                and call["values"][:2] == record["values"][:2]
                and call["tick"] <= record["tick"]
            ):
                del self.calls[slot]
                self.pairs += 1
                delta = record["tick"] - call["tick"]
                self.lifetimes.measure("d3d_call", delta)
                record["duration_ticks"] = delta
                longest = self.highlights.get("slowest D3D return")
                if longest is None or delta > longest["duration_ticks"]:
                    self.highlights["slowest D3D return"] = record
            else:
                self.unpaired += 1
                self.note("unpaired return", record)

    def flight_records(self) -> Iterator[traceevt.Record]:
        """Read one emergency snapshot, keeping guest output outside the decoder."""
        snap = self.flight
        assert snap is not None
        self.header = {
            "grammar_version": tracegrammar.GRAMMAR_VERSION,
            "tick_frequency": snap.frequency,
        }
        if snap.dropped:
            self.drops[0xFFFF] = snap.dropped
        with self.path.open("rb") as stream:
            stream.seek(snap.offset)
            remaining = snap.end - snap.offset
            for number, line in enumerate(stream, snap.line):
                if remaining <= 0:
                    break
                remaining -= len(line)
                if not line.startswith(b"FLIGHT|") or (
                    line.startswith(b"FLIGHT| fallback_dropped=")
                    and line.removeprefix(b"FLIGHT| fallback_dropped=").strip().isdigit()
                ):
                    continue
                parsed = tracegrammar.parse_line(line.decode("ascii", errors="replace"))
                if parsed and parsed["kind"] == "flight":
                    fields = ("tick", "lseq", "event_id", "thread_index", "argument")
                    if all(
                        parsed[k] < 1 << bits
                        for k, bits in zip(fields, (64, 64, 16, 16, 32), strict=True)
                    ):
                        yield {key: parsed[key] for key in fields}
                    else:
                        self.warn(f"out-of-range flight record on line {number}")
                else:
                    self.warn(f"malformed flight record on line {number}")
        if remaining != 0:
            raise ValueError("flight log changed during scan")
        if snap.dropped is None:
            self.warn("missing flight dump or fallback counter")

    def records(self) -> Iterator[Row]:
        if self.flight:
            yield from traceevt.checked_events(self.flight_records(), self.warn, flight=True)
        else:
            with self.path.open("rb") as stream:
                self.header = traceevt.read_header(stream)
                yield from traceevt.iter_events(stream, self.warn)

    def events(self) -> Iterator[Row]:
        for record in self.records():
            slot = record["thread_index"]
            event = record["event"]
            if event is None:
                self.warn(f"unknown event {record['event_id']} on thread {slot}")
                continue
            key = event["key"]
            if self.sync.ended:
                self.warn("event after sync completion")
            if key in {"sync_start", "sync_complete"}:
                start = key == "sync_start"
                if (
                    slot
                    or record["argument"] != 1
                    or start == self.sync.started
                    or (start and self.counts)
                ):
                    self.warn("invalid sync coverage marker")
                elif start:
                    self.sync.started = True
                else:
                    self.sync.ended = True
                continue
            if key.startswith("capture_"):
                self.window.control(key, record, self.counts.total(), self.warn)
                continue
            if key == "thread_attach":
                if self.threads.setdefault(slot, record["argument"]) != record["argument"]:
                    self.warn(f"conflicting thread IDs for slot {slot}")
                continue
            if key == "binary_dropped":
                self.drops[slot] += record["argument"]
                continue
            tick = record["tick"]
            if self.first is None or tick < self.first:
                self.first = tick
            self.last = max(tick, self.last)
            self.counts[key] += 1
            self.by_thread[slot] += 1
            if self.window.details:
                self.window.observe(record, key, self.counts.total(), self.warn)
            self.observe(record, key)
            view = self.selection
            if (
                (view.thread is None or view.thread == slot)
                and (view.channel is None or view.channel == event["channel"])
                and (view.event is None or view.event == key)
            ):
                self.selected += 1
                yield record
        if not self.flight:
            for slot in self.by_thread.keys() - self.threads.keys():
                self.warn(f"missing thread attachment for slot {slot}")
        if self.window.details and not self.window.details["ended"]:
            self.warn("trigger recording interrupted before end marker")
        if self.window.hit:
            self.highlights["capture trigger"] = self.window.hit
        self.lifetimes.finish()
        self.highlights.update(self.lifetimes.notable)
        for call in self.calls.values():
            self.note("unpaired call", call)

    def us(self, ticks: int) -> int:
        return ticks * 1_000_000 // self.header["tick_frequency"]

    def render(self, record: Row) -> Row:
        event = record["event"]
        slot = record["thread_index"]
        args = dict(zip(event["arguments"], record["values"], strict=True))
        display = " ".join(
            f"{name}={traceevt.format_argument(fmt, value)}"
            for (name, value), fmt in zip(args.items(), event["formats"], strict=True)
        )
        if event["key"] == "nt_begin":
            display += f" call={record['lseq'] & 0xFFFFFFFF}"
        if event["key"] == "wait_begin":
            display += f" wait_id={record['lseq'] & 0xFFFFFFFF}"
        if "mode" in record:
            display += f" mode={record['mode']}"
        result = {
            "time_us": self.us(record["tick"] - (self.first or 0)),
            "tick": str(record["tick"]),
            "thread_index": slot,
            "thread_id": self.threads.get(slot),
            "lseq": str(record["lseq"]),
            "channel": event["channel"],
            "event": event["key"],
            "arguments": args,
            "display": display,
        }
        if "duration_ticks" in record:
            result["duration_us"] = self.us(record["duration_ticks"])
            result["duration_ticks"] = str(record["duration_ticks"])
        if "objects" in record:
            result["objects"] = record["objects"]
        return result

    def status(self) -> str:
        if self.issue_count:
            return "invalid"
        if self.drops:
            return "lossy"
        if self.window.details and not self.window.hit:
            return "not_triggered"
        return "ok" if self.counts else "empty"

    def summary(self) -> Row:
        waits = [self.render(r) for r in list(self.lifetimes.waits.values())[:16]]
        return {
            "sync": self.sync.summary(
                self.status() == "ok" and not self.window.details and not self.flight, waits
            ),
            "file": self.path.name,
            "snapshot": asdict(self.flight) if self.flight else None,
            "trigger": self.window.details or None,
            "lifetimes": dict(self.lifetimes.totals),
            "audio_gaps": [
                {
                    "stream": stream,
                    "drain_tick": str(tick),
                    "refill_us": self.us(gap) if gap is not None else None,
                }
                for tick, stream, gap in self.lifetimes.audio_gaps
            ],
            "durations_us": {
                name: dict(
                    count=stats["count"],
                    total=self.us(stats["total"]),
                    maximum=self.us(stats["max"]),
                )
                for name, stats in self.lifetimes.durations.items()
            },
            "open_waits": waits,
            "source": "flight snapshot" if self.flight else "binary",
            "header": self.header,
            "status": self.status(),
            "events": self.counts.total(),
            "selected": self.selected,
            "span_us": self.us(self.last - (self.first or 0)),
            "origin_tick": str(self.first or 0),
            "counts": dict(self.counts.most_common()),
            "threads": [
                {"index": i, "id": self.threads.get(i), "events": self.by_thread[i]}
                for i in sorted(self.by_thread)
            ],
            "dropped": self.drops.total(),
            "dropped_by_thread": dict(self.drops),
            "issue_count": self.issue_count,
            "issues": self.issues,
            "d3d_pairs": self.pairs,
            "d3d_unpaired": self.unpaired + len(self.calls),
            "highlights": {label: self.render(row) for label, row in self.highlights.items()},
        }


class Window:
    """Rolling prefix, then stop retaining rows after the focus and its suffix."""

    def __init__(self, limit: int) -> None:
        self.limit = limit
        self.before: deque[Row] = deque(maxlen=limit)
        self.after: list[Row] = []
        self.found = False

    def add(self, row: Row | None, focus: bool) -> None:
        if not self.found and focus:
            self.found = True
            while len(self.before) > self.limit // 2:
                self.before.popleft()
        if row is None:
            return
        if not self.found:
            self.before.append(row)
        elif len(self.before) + len(self.after) < self.limit:
            self.after.append(row)

    def rows(self) -> list[Row]:
        return [*self.before, *self.after]


def signature(row: Row | None, ignore: set[str]) -> tuple[int, ...] | None:
    if row is None:
        return None
    values = row["values"]
    if ignore:
        values = [
            v for k, v in zip(row["event"]["arguments"], values, strict=True) if k not in ignore
        ]
    return (row["event_id"], *values)


def compare(current: Scan, baseline: Scan, limit: int, ignore: set[str]) -> tuple[list[Row], Row]:
    if current.selection.thread is None or baseline.selection.thread is None:
        raise ValueError("comparison requires a thread from each capture")
    before, after = Window(limit), Window(limit)
    change = None
    for index, (old, new) in enumerate(zip_longest(baseline.events(), current.events()), 1):
        # Exhaust both streams even after finding a difference to detect late loss.
        focus = change is None and signature(old, ignore) != signature(new, ignore)
        if focus:
            change = index
        before.add(old, focus)
        after.add(new, focus)
    reference = baseline.summary()
    valid = (
        reference["status"] == current.status() == "ok"
        and current.selected
        and baseline.selected
        and not current.window.details
        and not baseline.window.details
    )
    verdict = ("different" if change else "match") if valid else "inconclusive"
    return after.rows(), {
        "sync_comparison": compare_sync(baseline, current),
        "verdict": verdict,
        "first_difference": change,
        "ignored_fields": sorted(ignore),
        "baseline": reference,
        "baseline_thread": baseline.selection.thread,
        "baseline_rows": [baseline.render(r) for r in before.rows()],
        "baseline_focus": len(before.before) if change else None,
        "current_focus": len(after.before) if change else None,
    }


def compare_sync(old: Scan, new: Scan) -> Row:
    for scan in (old, new):
        info = scan.sync.summary(
            scan.status() == "ok" and not scan.window.details and not scan.flight, []
        )
        if info["limitations"]:
            return dict(verdict="inconclusive", reason=", ".join(info["limitations"]))
    return trace_sync.compare(old.sync, new.sync, old.selection.thread, new.selection.thread)


def sync_files(old: Path, new: Path) -> Row:
    scans = [Scan(p, Selection()) for p in (old, new)]
    try:
        for scan in scans:
            deque(scan.events(), maxlen=0)
        return compare_sync(*scans)
    except (OSError, ValueError) as error:
        return dict(verdict="inconclusive", reason=str(error))


def report(
    path: Path,
    selection: Selection = Selection(),
    *,
    limit: int = DEFAULT_LIMIT,
    flight: bool = False,
    session: int | None = None,
    dump: str = "last",
    across_threads: bool = False,
    tail: bool = False,
    around: str | None = None,
    baseline: Path | None = None,
    baseline_thread: int | None = None,
    ignore: tuple[str, ...] = (),
) -> Row:
    if not 1 <= limit <= 50000:
        raise ValueError("limit must be 1..50000")
    if flight and baseline:
        raise ValueError("comparison needs binary captures, not flight snapshots")
    if across_threads and (not around or selection.channel or selection.event):
        raise ValueError("--across-threads needs --around without channel or event filters")
    snap = trace_flight.select(path, session, dump) if flight else None
    scan = Scan(path, selection, snap)
    comparison = None
    focus = None
    if baseline:
        reference = Selection(
            baseline_thread if baseline_thread is not None else selection.thread,
            selection.channel,
            selection.event,
        )
        rows, comparison = compare(scan, Scan(baseline, reference), limit, set(ignore))
        focus = comparison["current_focus"]
    elif around is not None:
        if selection.thread is None:
            raise ValueError("--around requires --thread")
        window = Window(limit)
        for row in scan.events():
            window.add(row, around in (str(row["lseq"]), row["event"]["key"]))
        if not window.found:
            raise ValueError(f"no selected event matches {around}")
        rows = window.rows()
        focus = len(window.before)
        if across_threads:
            # Drain order is per slot. Replay only on request, choosing by QPC distance.
            anchor = rows[focus]
            scan = Scan(path, Selection(), snap)

            def proximity(row: Row) -> tuple[bool, int, tuple[int, int, int]]:
                return row != anchor, abs(row["tick"] - anchor["tick"]), order(row, scan.threads)

            rows = heapq.nsmallest(limit, scan.events(), key=proximity)
            rows.sort(key=lambda r: order(r, scan.threads))
            if anchor not in rows:
                raise ValueError("capture changed during context scan")
            focus = rows.index(anchor)
    else:
        choose = heapq.nlargest if tail else heapq.nsmallest
        rows = choose(limit, scan.events(), key=lambda r: order(r, scan.threads))
        rows.sort(key=lambda r: order(r, scan.threads))
    return {
        "schema_version": 1,
        **scan.summary(),
        "selection": {
            "thread": selection.thread,
            "channel": selection.channel,
            "event": selection.event,
            "tail": tail,
            "around": around,
            "across_threads": across_threads,
        },
        "focus": focus,
        "comparison": comparison,
        "rows": [scan.render(r) for r in rows],
    }


def fault_history(path: Path, code: int, eip: int) -> Row | None:
    """Require consecutive EIP/code records on one non-shared flight slot."""
    try:
        snap = trace_flight.select(path, None, "last")
        scan = Scan(path, Selection(), snap)
        tails: dict[int, deque[Row]] = {}
        match = None
        for row in scan.events():
            slot = row["thread_index"]
            if slot in (0, 0xFFFF):
                continue
            if slot not in tails:
                if len(tails) >= 256:
                    return None
                tails[slot] = deque(maxlen=10)
            tail = tails[slot]
            if (
                row["event"]["key"] == "exception"
                and row["argument"] == code
                and tail
                and tail[-1]["event"]["key"] == "exception_eip"
                and tail[-1]["argument"] == eip
                and tail[-1]["lseq"] + 1 == row["lseq"]
            ):
                if match is not None:
                    return None
                match = dict(
                    thread=slot,
                    lseq=str(row["lseq"]),
                    session=snap.session,
                    dump=snap.number,
                    records=[scan.render(r) for r in list(tail)[:-1]],
                )
            tail.append(row)
        if match:
            match.update(status=scan.status(), issues=scan.issues, dropped=scan.drops.total())
        return match
    except OSError, ValueError:
        return None


def save_perfetto(data: Row, path: Path) -> None:
    """Chrome JSON instants on stable slot tracks, plus same-thread durations."""
    events: list[Row] = []
    frequency = data["header"]["tick_frequency"]
    origin = int(data["origin_tick"])
    for thread in data["threads"]:
        slot = thread["index"]
        tid = thread["id"]
        name = f"t{slot}" + (f" · 0x{tid:08X}" if tid is not None else "")
        events.append(
            {"ph": "M", "pid": 1, "tid": slot, "name": "thread_name", "args": {"name": name}}
        )
    packets: dict[tuple[int, int], list[Row]] = {}
    for row in data["rows"]:
        args = {
            **row["arguments"],
            "lseq": row["lseq"],
            "tick": row["tick"],
            "display": row["display"],
            "capture_status": data["status"],
        }
        event = {
            "pid": 1,
            "tid": row["thread_index"],
            "cat": row["channel"],
            "name": row["event"],
            "ts": (int(row["tick"]) - origin) * 1_000_000 / frequency,
        }
        if "duration_us" in row:
            duration = int(row["duration_ticks"]) * 1_000_000 / frequency
            args["duration_us"] = duration
            if duration and row["event"] in ("wait_end", "d3d_return", "nt_end"):
                events.append(
                    {
                        **event,
                        "ph": "X",
                        "name": row["event"] + " duration",
                        "ts": (int(row["tick"]) - origin - int(row["duration_ticks"]))
                        * 1_000_000
                        / frequency,
                        "dur": duration,
                        "args": args,
                    }
                )
        events.append({**event, "ph": "i", "s": "t", "args": args})
        if row["event"] in ("audio_submit", "audio_finish") and data["status"] == "ok":
            packets.setdefault((args["stream"], args["packet"]), []).append({**event, "args": args})
    # Explicit packet identities can cross tracks. Never draw wakeup arrows
    # merely because a signal and a wait used the same object.
    for number, pair in enumerate(packets.values(), 1):
        if len(pair) != 2:
            continue
        start, finish = pair
        if (
            start["name"] == "audio_submit"
            and finish["name"] == "audio_finish"
            and start["args"]["bytes"] == finish["args"]["bytes"]
            and start["tid"] != finish["tid"]
            and start["ts"] < finish["ts"]
        ):
            events.append({**start, "ph": "s", "id": number, "name": "audio packet"})
            events.append({**finish, "ph": "f", "id": number, "name": "audio packet", "bp": "e"})
    path.write_text(json.dumps({"traceEvents": events}), encoding="utf-8")


def save_html(data: Row, path: Path) -> None:
    template = Path(__file__).with_name("trace") / "report.html"
    # This JSON is inside a raw-text script element. Never allow a literal end tag.
    payload = json.dumps(data, separators=(",", ":")).replace("<", "\\u003c")
    path.write_text(
        template.read_text(encoding="utf-8").replace("__REPORT__", payload), encoding="utf-8"
    )


def configure(env: dict[str, str], folder: Path, channels: set[str]) -> Path:
    existing = {s.strip().lower() for s in env.get("CXBX_TRACE", "").split(",") if s.strip()}
    existing.update(channels)
    path = (folder / "events.evt").resolve()
    env["CXBX_TRACE"] = ",".join(sorted(existing))
    env["CXBX_TRACE_EVT_FILE"] = str(path)
    return path


def collect(path: Path, channels: set[str] | None = None, trigger: str | None = None) -> Row:
    """Keep title evidence usable even if the guest died before writing a header."""
    if not path.is_file():
        return {"status": "missing", "error": "no event file created"}
    try:
        # Closing the launcher's job can release the guest writer just after
        # the launcher exits. Retry sharing violations for a bounded interval.
        for attempt in range(11):
            try:
                data = report(path)
                break
            except PermissionError:
                if attempt == 10:
                    raise
                time.sleep(0.05)
    except (OSError, ValueError) as error:
        return {"status": "invalid", "error": str(error), "file": path.name}
    if trigger and (data["trigger"] or {}).get("reason") != trigger:
        data["status"] = "invalid"
        data["issues"].append("Requested trigger missing from capture, check runtime support")
        data["issue_count"] += 1
    if channels:
        data["requested_channels"] = sorted(channels)
        if data["status"] == "ok" and not any(
            EVENTS[key]["channel"] in channels for key in data["counts"]
        ):
            data["status"] = "empty"
            data["issues"].append("No events from requested channels")
            data["issue_count"] += 1
    summary = {
        k: data[k]
        for k in ("file", "status", "events", "dropped", "counts", "issues", "trigger", "lifetimes")
    }
    if data["audio_gaps"]:
        summary["audio_gaps"] = data["audio_gaps"]
    if "audio_refill" in data["durations_us"]:
        summary["audio_refill_us"] = data["durations_us"]["audio_refill"]
    try:
        destination = path.with_name("trace.html")
        save_html(data, destination)
        summary["report"] = destination.name
    except OSError as error:
        summary.update(status="error", error=str(error))
    return summary


def describe(row: Row) -> str:
    return (
        f"{row['time_us']:>10} us  t{row['thread_index']} #{row['lseq']} "
        f"{row['event']} {row['display']}"
        + (f" ({row['duration_us']} us)" if "duration_us" in row else "")
    )


def print_sync_comparison(change: Row) -> None:
    print("NT comparison", change["verdict"])
    for row in change.get("producer_changes", [change]):
        if "reason" in row:
            print(" ", row["reason"], row.get("op", ""), row.get("caller", ""))
        if wait := row.get("changed_wait"):
            print(" ", wait["op"], wait["caller"], wait["baseline"], "->", wait["candidate"])
        if "next_check" in row:
            print(" ", row["source"], row["next_check"])


def print_report(data: Row, show_rows: bool) -> None:
    if data["source"] == "flight snapshot":
        snap = data["snapshot"]
        print(
            f"Session {snap['session']} dump {snap['number']} at byte {snap['offset']}, "
            f"latest exception {snap['exception']}. Slot 65535 is shared."
        )
    print(
        f"{data['file']}  {data['status']}  {data['events']} events / {data['span_us']} us  "
        f"{data['dropped']} dropped  {data['issue_count']} issues"
    )
    for message in data["issues"]:
        print(f"  warning: {message}")
    print("  " + "  ".join(f"{key}={count}" for key, count in data["counts"].items()))
    print("  " + "  ".join(f"t{r['index']}={r['events']}" for r in data["threads"]))
    if data["trigger"]:
        print("  Trigger", data["trigger"])
    if data["lifetimes"]:
        print("  " + "  ".join(f"{key}={n}" for key, n in data["lifetimes"].items()))
    for label, row in data["highlights"].items():
        print(f"  {label}  {describe(row)}")
    sync = data["sync"]
    if sync["operations"] or sync["delivery"]:
        print(
            "  NT operations",
            sync["operations"],
            "coverage",
            sync["coverage"],
            *sync["limitations"],
        )
        for wait in sync["open_waits"]:
            print("  Open NT wait", wait)
        if sync["delivery"]:
            print("  Audio delivery", sync["delivery"])
    diff = data["comparison"]
    if diff:
        print_sync_comparison(diff["sync_comparison"])
        old = diff["baseline"]
        print(f"vs {old['file']} ({old['status']}, {old['selected']} selected)  {diff['verdict']}")
        if diff["first_difference"]:
            print(f"  first differing event #{diff['first_difference']}")
            for name, rows, index in (
                ("old", diff["baseline_rows"], diff["baseline_focus"]),
                ("new", data["rows"], data["focus"]),
            ):
                print(
                    f"  {name}  "
                    + (describe(rows[index]) if index < len(rows) else "end of stream")
                )
    print(f"Window of {len(data['rows'])} / {data['selected']} selected events")
    if show_rows:
        for index, row in enumerate(data["rows"]):
            print(("> " if index == data["focus"] else "  ") + describe(row))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, help="candidate .evt or run_title output directory")
    parser.add_argument(
        "--flight", action="store_true", help="inspect one emergency dump in run.log"
    )
    parser.add_argument(
        "--across-threads",
        action="store_true",
        help="include nearest events from all threads around the selected hit",
    )
    parser.add_argument("--session", type=int, help="flight session number from --list-dumps")
    parser.add_argument("--dump", help="flight snapshot number or last (default)")
    parser.add_argument("--list-dumps", action="store_true", help="index flight snapshots")
    parser.add_argument("--thread", type=int, help="producer slot (t1 = 1), not OS thread ID")
    parser.add_argument("--channel", choices=sorted(tracegrammar.CHANNELS))
    parser.add_argument("--event", choices=sorted(EVENTS))
    parser.add_argument("--limit", type=int, help="rows per window (24 terminal, 2000 file)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--tail", action="store_true", help="show latest events")
    mode.add_argument("--around", metavar="EVENT_OR_LSEQ", help="center on first hit in --thread")
    mode.add_argument("--compare", type=Path, metavar="BASELINE", help="compare selected thread")
    parser.add_argument("--baseline-thread", type=int, help="baseline slot (defaults to --thread)")
    parser.add_argument(
        "--ignore-field",
        action="append",
        default=[],
        choices=sorted({a for e in EVENTS.values() for a in e["arguments"]}),
        help="exclude this argument from comparison only (repeatable)",
    )
    parser.add_argument("--html", type=Path, help="save a standalone interactive report")
    parser.add_argument("--perfetto", type=Path, help="export the candidate window as Chrome JSON")
    parser.add_argument("--json", type=Path, help="save a structured report")
    args = parser.parse_args(argv)
    if (args.list_dumps or args.session is not None or args.dump is not None) and not args.flight:
        parser.error("snapshot options require --flight")
    if not args.compare and (args.baseline_thread is not None or args.ignore_field):
        parser.error("--baseline-thread and --ignore-field require --compare")
    if args.event and args.channel and EVENTS[args.event]["channel"] != args.channel:
        parser.error("event is outside the chosen channel")
    limit = (
        args.limit
        if args.limit is not None
        else (DEFAULT_LIMIT if args.html or args.json or args.perfetto else 24)
    )

    def capture(path: Path) -> Path:
        return path / ("run.log" if args.flight else "events.evt") if path.is_dir() else path

    try:
        source = capture(args.file)
        if args.list_dumps:
            for snap in trace_flight.snapshots(source):
                print(
                    f"session={snap.session} dump={snap.number} offset={snap.offset} "
                    f"records={snap.records} fallback_dropped={snap.dropped} "
                    f"footer={'missing' if snap.dropped is None else 'present'} "
                    f"latest_exception={snap.exception} tick={snap.latest_tick}"
                )
            return 0
        baseline = capture(args.compare) if args.compare else None
        used = [source] + ([baseline] if baseline else [])
        for output in (args.html, args.json, args.perfetto):
            if output:
                if any(
                    output.resolve() == p.resolve()
                    or (output.exists() and p.exists() and output.samefile(p))
                    for p in used
                ):
                    raise ValueError("use distinct input and output paths")
                used.append(output)
        data = report(
            source,
            Selection(args.thread, args.channel, args.event),
            limit=limit,
            tail=args.tail,
            flight=args.flight,
            session=args.session,
            dump=args.dump or "last",
            across_threads=args.across_threads,
            around=args.around,
            baseline=baseline,
            baseline_thread=args.baseline_thread,
            ignore=tuple(args.ignore_field),
        )
        if args.html:
            save_html(data, args.html)
        if args.perfetto:
            save_perfetto(data, args.perfetto)
        if args.json:
            args.json.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
        print_report(data, not args.html and not args.json and not args.perfetto)
        if data["comparison"]:
            return {"match": 0, "different": 1, "inconclusive": 2}[data["comparison"]["verdict"]]
        return 0 if data["status"] == "ok" and data["selected"] else 2
    except (OSError, ValueError) as error:
        print(f"trace_report: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
