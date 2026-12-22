# SPDX-License-Identifier: MIT
"""Index independent emergency dumps by file offsets without retaining ring histories."""

from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

import traceevt
import tracegrammar


@dataclass
class Snapshot:
    session: int
    number: int
    frequency: int
    offset: int
    end: int
    line: int
    records: int = 0
    dropped: int | None = None
    latest_tick: int | None = None
    exception: str | None = None


def snapshots(path: Path) -> Iterator[Snapshot]:
    session = number = offset = frequency = 0
    pending = None
    needle = f" event={traceevt.event_id('exception')} ".encode()
    with path.open("rb") as stream:
        for index, raw in enumerate(stream, 1):
            start = offset
            offset += len(raw)
            if raw.startswith(b"TRACE| v=") and b" start " in raw:
                if pending:
                    yield pending
                    pending = None
                header = tracegrammar.parse_line(raw.decode("ascii", "replace"))
                if (
                    not header
                    or header["kind"] != "start"
                    or header["version"] != tracegrammar.GRAMMAR_VERSION
                    or not header["qpc_hz"]
                ):
                    raise ValueError(f"unsupported trace header on line {index}")
                frequency = header["qpc_hz"]
                session += 1
                number = 0
            elif raw.startswith(b"FLIGHT|"):
                if not frequency:
                    raise ValueError("missing trace header before flight dump")
                if pending is None:
                    number += 1
                    pending = Snapshot(session, number, frequency, start, offset, index)
                pending.end = offset
                count = raw.removeprefix(b"FLIGHT| fallback_dropped=").strip()
                if count.isdigit():
                    pending.dropped = int(count)
                    yield pending
                    pending = None
                else:
                    pending.records += 1
                    if needle in raw:
                        record = tracegrammar.parse_line(raw.decode("ascii", "replace"))
                        if record and (
                            pending.latest_tick is None or record["tick"] > pending.latest_tick
                        ):
                            pending.latest_tick = record["tick"]
                            pending.exception = f"0x{record['argument']:08X}"
    if pending:
        yield pending
    if not session:
        raise ValueError("missing trace header")
    if not number:
        # Keep a later empty session visible to selection instead of falling back silently.
        yield Snapshot(session, 1, frequency, offset, offset, 0)


def select(path: Path, session: int | None, dump: str) -> Snapshot:
    chosen = None
    for snap in snapshots(path):
        if session is None and snap.session != 1:
            raise ValueError("multiple trace sessions, specify --session")
        if session is not None and session != snap.session:
            continue
        if dump in ("last", str(snap.number)):
            chosen = snap
    if chosen is None:
        raise ValueError("flight session or dump not found")
    return chosen
