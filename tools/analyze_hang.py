#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Summarize polling, waits, GPU progress and file activity in an existing title log."""

import argparse
import heapq
import json
import re
import sys
from collections import deque
from itertools import islice
from pathlib import Path
from typing import Any

from run_audit import Files, Locks

type Row = dict[str, Any]
PROGRESS = re.compile(
    rb"(?:NVCRC\||NVDRAW\||FRMPROF\||Initial thread starting|XT\| #result|"
    rb"batch process exited|VSH\| cpu_draw|NV2A overlay received visible pixels)"
)
POLL = re.compile(
    rb"(?:MMIO|physical compare|PGRAPH|PFIFO|SYNC\||WaitFor|wait=|semaphore|WBINVD|polling)", re.I
)


def sampler(path: Path) -> list[Row]:
    threads: list[Row] = []
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if m := re.match(r"# tid (\d+): (\d+) samples, (\d+) outside waits", line):
                threads.append(
                    dict(tid=int(m[1]), samples=int(m[2]), outside_waits=int(m[3]), hotspots=[])
                )
            elif threads and (m := re.match(r"\s+(.+\+0x[0-9a-fA-F]+)\s+(\d+)\s+([\d.]+)%", line)):
                threads[-1]["hotspots"].append(
                    dict(location=m[1], samples=int(m[2]), wait="(wait)" in line)
                )
    return threads


def watch_message(line: bytes, address: int | None) -> str | None:
    """Read explicit messages or a selected little-endian watchdog snapshot."""
    if line.startswith(b'WATCHDATA: message="') and line.endswith(b'"'):
        raw = line[len(b'WATCHDATA: message="') : -1][:256]
    elif address is not None and line.startswith(b"WATCHDOG: mem"):
        match = re.fullmatch(
            rb"WATCHDOG: mem2? 0x([0-9a-fA-F]{8}):((?: [0-9a-fA-F]{8}){1,64})", line
        )
        if not match or int(match[1], 16) != address:
            return None
        raw = b"".join(int(word, 16).to_bytes(4, "little") for word in match[2].split())
        raw, end, _ = raw.partition(b"\0")
        if not end:
            return None
    else:
        return None
    return raw.decode("ascii") if raw and all(32 <= c < 127 for c in raw) else None


def watch_address(value: str) -> int:
    if not re.fullmatch(r"(?:0[xX])?[a-fA-F0-9]{1,8}", value):
        raise argparse.ArgumentTypeError("expected a hexadecimal guest address")
    address = int(value, 16)
    if not 0 < address <= 0xFFFFFF80:
        raise argparse.ArgumentTypeError("the 128-byte watch must fit in guest address space")
    return address


def analyze(path: Path, limit: int = 10, *, watch_text: int | None = None) -> Row:
    if limit < 1:
        raise ValueError("limit must be positive")
    recent: deque[Row] = deque(maxlen=limit)
    messages: deque[Row] = deque(maxlen=limit)
    last_file_line = None
    sync: deque[Row] = deque(maxlen=4)
    callback: Row | None = None
    files = Files(limit)
    locks = Locks()
    spans: list[tuple[int, int, int, bytes]] = []
    polls: dict[bytes, list[int]] = {}
    dropped = 0
    first = total = 0
    prev = b""

    def finish(end: int) -> None:
        nonlocal dropped
        count = end - first + 1
        if not prev or not POLL.search(prev):
            return
        key = prev[:512]
        # The compact drainer emits deltas. Separate lines with the same
        # comparison key may carry different counts.
        if b"): MMIO poll eip=" in prev:
            prefix, _, delta = prev.rpartition(b" count=")
            if delta.isdigit() and len(delta) <= 10:
                key = prefix[:512]
                count *= int(delta)
        if key in polls or len(polls) < 8192:
            stats = polls.setdefault(key, [0, first, end])
            stats[0] += count
            stats[2] = end
        else:
            dropped += count
        if count > 1:
            heapq.heappush(spans, (count, first, end, key))
            if len(spans) > limit:
                heapq.heappop(spans)

    with path.open("rb") as stream:
        for total, raw in enumerate(stream, 1):
            line = raw.rstrip(b"\r\n")
            if line != prev:
                finish(total - 1)
                first, prev = total, line
            elif not line.startswith(
                (b"FIO|", b"FILEIO|", b"SYNC| cs-", b"WATCHDATA:", b"WATCHDOG: mem")
            ) and not PROGRESS.search(line):
                continue
            if PROGRESS.search(line):
                recent.append(dict(line=total, event=line[:256].decode(errors="replace")))
            if line.startswith((b"FIO|", b"FILEIO|")):
                files.observe(line, total)
                last_file_line = total
            elif line.startswith(b"SYNC| "):
                if line.startswith((b"SYNC| cs-enter ", b"SYNC| cs-held ")):
                    locks.observe(line, total)
                sync.append(dict(line=total, event=line[:256].decode(errors="replace")))
            elif line.startswith(b"WATCHDATA: address="):
                callback = dict(line=total, event=line[:192].decode(errors="replace"))
            elif line.startswith(b"WATCHDATA: stack:") and callback:
                if callback["line"] == total - 1:
                    callback["stack_words"] = line[17:305].decode(errors="replace").split()
            elif line.startswith(b"WATCH") and (message := watch_message(line, watch_text)):
                if messages and messages[-1]["text"] == message:
                    messages[-1]["last_line"] = total
                    messages[-1]["observations"] += 1
                else:
                    messages.append(
                        dict(
                            text=message,
                            first_line=total,
                            last_line=total,
                            observations=1,
                            preceding_file_line=last_file_line,
                            preceding_transfers=list(islice(reversed(files.recent), 3))[::-1],
                            preceding_sync=list(sync),
                            pending_locks=list(islice(locks.waiting.values(), 4)),
                            callback=callback
                            if callback
                            and "stack_words" in callback
                            and callback["line"] == total - 2
                            and line.startswith(b"WATCHDATA:")
                            else None,
                        )
                    )
    finish(total)
    return dict(
        schema_version=1,
        lines=total,
        bytes=path.stat().st_size,
        untracked_poll_lines=dropped,
        poll_totals=[
            dict(count=n, first_line=a, last_line=b, event=text.decode(errors="replace"))
            for text, (n, a, b) in heapq.nlargest(limit, polls.items(), key=lambda item: item[1][0])
        ],
        repeated_polls=[
            dict(count=n, first_line=a, last_line=b, event=text.decode(errors="replace"))
            for n, a, b, text in sorted(spans, reverse=True)
        ],
        last_progress=list(recent),
        watch_messages=list(messages),
        locks=locks.summary(limit),
        **files.summary(),
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("log", type=Path)
    ap.add_argument("--samples", type=Path, help="saved sampler.py output")
    ap.add_argument("--limit", type=int, default=10)
    ap.add_argument(
        "--watch-text",
        type=watch_address,
        help="decode a NUL-terminated ASCII diagnostic at this hex CXBX_WATCH_MEM address",
    )
    args = ap.parse_args()
    try:
        report = analyze(
            args.log / "run.log" if args.log.is_dir() else args.log,
            args.limit,
            watch_text=args.watch_text,
        )
        if args.samples:
            report["sampled_threads"] = sampler(args.samples)
        print(json.dumps(report, indent=2))
        return 0
    except (OSError, ValueError) as error:
        print(f"analyze_hang: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
