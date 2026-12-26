# SPDX-License-Identifier: MIT
"""Stream the existing FIO and SYNC text audits. Line order is observation order."""

import re
from collections import Counter, deque
from collections.abc import Iterator
from itertools import zip_longest
from pathlib import Path
from typing import Any

type Row = dict[str, Any]
FIELDS = re.compile(rb'(\w+)=(?:"([^"]*)"|(\S+))')
MAX_TRACKED = 16384


def number(value: str | None) -> int | None:
    if value and len(value) <= 20:
        try:
            n = int(value, 0)
            if 0 <= n < 1 << 64:
                return n
        except ValueError:
            pass
    return None


def fields(line: bytes) -> dict[str, str]:
    return {k.decode(): (v or u).decode(errors="replace") for k, v, u in FIELDS.findall(line)}


class Files:
    def __init__(self, limit: int) -> None:
        self.limit = limit
        self.events: Counter[str] = Counter()
        self.reads: Counter[str] = Counter()
        self.handles: dict[int, str] = {}
        self.errors: deque[Row] = deque(maxlen=limit)
        self.recent: deque[Row] = deque(maxlen=limit)
        self.totals: Counter[str] = Counter()
        self.first: dict[str, Row] = {}
        self.slowest: Row | None = None
        self.active: dict[tuple[int, int], Row] = {}
        self.pending: dict[tuple[int, int], Row] = {}

    def observe(self, line: bytes, index: int) -> Row | None:
        parts = line.split(None, 2)
        if len(parts) < 3:
            self.totals["malformed"] += 1
            return None
        op = parts[1].decode(errors="replace")
        self.events[op] += 1
        data = fields(line)
        handle = number(data.get("src" if op == "dup" else "handle"))
        path = data.get("path") or self.handles.get(handle if handle is not None else -1)
        tid = number(data.get("tid"))
        keypair = (tid, handle) if tid is not None and handle is not None else None
        if op == "read-begin":
            if keypair is None or keypair in self.active or len(self.active) >= MAX_TRACKED:
                self.totals["untracked"] += 1
            else:
                self.active[keypair] = dict(
                    line=index,
                    tid=tid,
                    handle=handle,
                    path=path,
                    caller=data.get("caller"),
                    length=number(data.get("len")),
                )
            return None
        if "status" not in data:
            self.totals["missing_status"] += 1
        status = number(data.get("status", "0"))
        if status is None or status > 0xFFFFFFFF:
            self.totals["malformed"] += 1
            return None
        row: Row = dict(line=index, tid=tid, op=op, path=path, status=f"0x{status:08X}")
        for key in ("off", "len", "pos", "info", "name", "mask", "disp", "opts"):
            if key in data:
                row[key] = (
                    data[key]
                    if key in ("name", "mask") or data[key] in ("current", "invalid")
                    else number(data[key])
                )
                if row[key] is None:
                    self.totals["malformed"] += 1
        if op in ("read", "write") and keypair:
            if op == "read" and (begin := self.active.pop(keypair, None)):
                row["path"] = path = begin["path"]
                row["caller"] = begin["caller"]
            # Level 2 logs completion inline before the same thread can submit again.
            self.pending.pop(keypair, None)
            if status == 0x103 and len(self.pending) < MAX_TRACKED:
                self.pending[keypair] = row
        if op in ("read-completion", "write-completion"):
            request = self.pending.pop(keypair, None) if keypair else None
            if (
                not request
                or request["op"] != op.removesuffix("-completion")
                or number(data.get("wait")) != 0
                or status == 0x103
            ):
                self.totals["unconfirmed_completion"] += 1
                return None
            row.update(path=request["path"], len=request.get("len"), off=request.get("off"))
            path = request["path"]
            self.totals["confirmed_completion"] += 1
        if status & 0x80000000:
            row.pop("info", None)
        if status == 0x103:
            row.pop("info", None)
            self.totals["pending"] += 1
        if op in ("read", "write"):
            if path is None and handle == 0xFFFFFFFF and status == 0xC0000008:
                row["path"] = "<invalid handle>"
            elif path is None:
                self.totals["unknown_path"] += 1
            elapsed = number(data.get("elapsed_us"))
            if elapsed is not None:
                self.totals["timed_calls"] += 1
                self.totals["call_us"] += elapsed
                if self.slowest is None or elapsed > self.slowest["elapsed_us"]:
                    self.slowest = {**row, "elapsed_us": elapsed}
            self.recent.append(row)
        if status & 0x80000000:
            if not (op == "querydir" and status == 0x80000006):
                self.errors.append(row)
                self.totals["failed"] += 1
                self.first.setdefault(op, row)
            return row
        if op in ("open", "dup") and status == 0:
            dest = number(data.get("dst")) if op == "dup" else handle
            if dest is not None:
                if dest in self.handles or len(self.handles) < MAX_TRACKED:
                    self.handles[dest] = path or "?"
                else:
                    self.totals["untracked"] += 1
        elif op == "close" and handle is not None and status == 0:
            self.handles.pop(handle, None)
        elif op in ("read", "read-completion", "write", "write-completion") and status == 0:
            if op == "read":
                label = path or "?"
                if len(self.reads) < MAX_TRACKED or label in self.reads:
                    self.reads[label] += 1
                else:
                    self.totals["untracked"] += 1
            actual = row.get("info")
            op = op.removesuffix("-completion")
            if actual is not None and actual != 0xFFFFFFFF:
                self.totals[op + "_bytes"] += actual
                if status == 0 and "status" in data and path and path.upper().startswith("U:\\"):
                    self.totals["user_data_" + op + "_bytes"] += actual
                if row.get("len") is not None and actual < row["len"]:
                    self.totals["short_" + op] += 1
                    self.first.setdefault("short_" + op, row)
        return row

    def summary(self) -> Row:
        return dict(
            file_events=dict(self.events),
            read_calls=self.reads.most_common(self.limit),
            recent_file_errors=list(self.errors),
            recent_transfers=list(self.recent),
            file_totals=dict(self.totals),
            first_file_issues=self.first,
            slowest_transfer=self.slowest,
            reads_without_return=len(self.active),
            read_starts=list(self.active.values())[: self.limit],
        )


class Locks:
    """A pending enter carries both guest thread pointers in the same namespace."""

    def __init__(self) -> None:
        self.waiting: dict[int, Row] = {}
        self.untracked = 0
        self.enters = 0

    def observe(self, line: bytes, index: int) -> None:
        data = fields(line)
        tid = number(data.get("tid"))
        cs = number(data.get("cs"))
        if tid is None or cs is None:
            self.untracked += 1
            return
        if line.startswith(b"SYNC| cs-held"):
            if self.waiting.get(tid, {}).get("cs") == cs:
                self.waiting.pop(tid)
            return
        self.enters += 1
        if len(self.waiting) >= MAX_TRACKED and tid not in self.waiting:
            self.untracked += 1
            return
        self.waiting[tid] = dict(
            line=index,
            tid=tid,
            cs=cs,
            guest=number(data.get("guest")),
            owner=number(data.get("owner")),
            caller=data.get("caller"),
        )

    def summary(self, limit: int) -> Row:
        # A sampled owner can change. Never join host TIDs to guest pointers,
        # infer ownership of events, or treat recursive acquisition as a cycle.
        counts = Counter(r["guest"] for r in self.waiting.values())
        edges = {
            r["guest"]: r for r in self.waiting.values() if r["guest"] and counts[r["guest"]] == 1
        }
        seen: set[int] = set()
        cycles = []
        for start in edges:
            route: dict[int, int] = {}
            node = start
            while node in edges and node not in seen:
                seen.add(node)
                route[node] = len(route)
                node = edges[node]["owner"]
            if node in route and len(route) - route[node] > 1:
                cycles.append([edges[g] for g in list(route)[route[node] :]])
        return dict(
            enters=self.enters,
            untracked=self.untracked,
            pending=len(self.waiting),
            pending_examples=list(self.waiting.values())[:limit],
            cycle_candidates=cycles[:limit],
        )


def transfers(path: Path, audit: Files) -> Iterator[Row]:
    with path.open("rb") as stream:
        for index, line in enumerate(stream, 1):
            if line.startswith((b"FIO|", b"FILEIO|")):
                row = audit.observe(line, index)
                if row and row["op"] in (
                    "read",
                    "read-completion",
                    "write",
                    "write-completion",
                    "seek",
                    "open",
                    "querydir",
                    "resolve",
                ):
                    yield {k: v for k, v in row.items() if k not in ("caller", "tid")}


def compare_files(baseline: Path, current: Path) -> Row:
    """Compare path and result, ignoring handle allocation, thread IDs and timing."""
    a, b = Files(1), Files(1)
    first = None
    count = 0
    for count, (old, new) in enumerate(
        zip_longest(transfers(baseline, a), transfers(current, b)), 1
    ):
        if first is None and (not old or not new or old | {"line": 0} != new | {"line": 0}):
            first = dict(index=count, baseline=old, current=new)
    valid = all(
        f.events["open"]
        and not f.active
        and f.totals["pending"] == f.totals["confirmed_completion"]
        and not any(
            f.totals[k]
            for k in (
                "malformed",
                "untracked",
                "unknown_path",
                "missing_status",
                "unconfirmed_completion",
            )
        )
        for f in (a, b)
    )
    return dict(
        verdict=("different" if first else "match") if valid and count else "inconclusive",
        first_difference=first,
        compared=count,
    )
