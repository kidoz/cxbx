#!/usr/bin/env python3
"""Decode versioned CXBX binary trace event files."""

from __future__ import annotations

import argparse
import json
import struct
import sys
import tempfile
from collections import deque
from collections.abc import Callable, Iterable, Iterator
from pathlib import Path
from typing import Any, BinaryIO

import tracegrammar

HEADER = struct.Struct("<8sHHHHQII")
RECORD = struct.Struct("<QQHHI")
MAGIC = b"CXBXEVT\0"
FILE_VERSION = 1
RECORD_SCHEMA_VERSION = 1


def event_id(key: str) -> int:
    for identifier, event in tracegrammar.EVENTS.items():
        if event["key"] == key:
            return identifier
    raise ValueError(f"registry does not define {key}")


def format_argument(value_format: str, value: int) -> str:
    if value_format == "hex":
        return f"0x{value:08X}"
    if value_format == "dec":
        return str(value)
    if value_format == "bool":
        return "1" if value else "0"
    value_set = tracegrammar.VALUE_SETS[value_format]
    return str(value_set["values"].get(value, f"0x{value:08X}"))


type Record = dict[str, int]
type Logical = dict[str, Any]


def iter_logical_records(
    records: Iterable[Record], warn: Callable[[str], None]
) -> Iterator[Logical]:
    """Look ahead by at most one group. Leave a malformed group's tail for resync."""
    enum_ids = {event["enum"]: identifier for identifier, event in tracegrammar.EVENTS.items()}
    groups = {
        identifier: tuple(enum_ids[enum] for enum in event["continuations"])
        for identifier, event in tracegrammar.EVENTS.items()
    }
    continuations = {item for group in groups.values() for item in group}
    source = enumerate(records)
    pending: deque[tuple[int, Record]] = deque()
    while True:
        item = pending.popleft() if pending else next(source, None)
        if item is None:
            return
        index, record = item
        identifier = record["event_id"]
        if identifier in continuations:
            warn(f"orphan continuation event {identifier} at record {index}")
            continue
        event = tracegrammar.EVENTS.get(identifier)
        values = [record["argument"]]
        if event is None:
            yield {"event": None, "values": values, **record}
            continue
        expected = groups[identifier]
        for offset, expected_id in enumerate(expected):
            if offset == len(pending):
                following = next(source, None)
                if following is None:
                    warn(f"event {event['key']} ends with a partial record group")
                    break
                pending.append(following)
            continuation = pending[offset][1]
            if (
                continuation["event_id"] != expected_id
                or continuation["tick"] != record["tick"]
                or continuation["lseq"] != record["lseq"]
                or continuation["thread_index"] != record["thread_index"]
            ):
                warn(f"event {event['key']} has a malformed record group")
                break
            values.append(continuation["argument"])
        else:
            for _ in expected:
                pending.popleft()
            yield {"event": event, "values": values, **record}


def assemble_logical_records(records: list[Record]) -> tuple[list[Logical], list[str]]:
    violations: list[str] = []
    return list(iter_logical_records(records, violations.append)), violations


def read_header(stream: BinaryIO) -> dict[str, int]:
    data = stream.read(HEADER.size)
    if len(data) < HEADER.size:
        raise ValueError("event file is shorter than its header")
    magic, file_version, grammar_version, schema_version, header_size, frequency, record_size, _ = (
        HEADER.unpack(data)
    )
    if magic != MAGIC:
        raise ValueError("invalid event-file magic")
    if file_version != FILE_VERSION:
        raise ValueError(f"unsupported event-file version {file_version}")
    if grammar_version != tracegrammar.GRAMMAR_VERSION:
        raise ValueError(f"unsupported grammar version {grammar_version}")
    if schema_version != RECORD_SCHEMA_VERSION or record_size != RECORD.size:
        raise ValueError("unsupported record schema")
    if not frequency:
        raise ValueError("invalid zero tick frequency")
    extra = header_size - HEADER.size
    if extra < 0 or len(stream.read(extra)) != extra:
        raise ValueError("invalid event-file header size")
    return {
        "file_version": file_version,
        "grammar_version": grammar_version,
        "record_schema_version": schema_version,
        "tick_frequency": frequency,
        "record_size": record_size,
    }


def iter_records(stream: BinaryIO) -> Iterator[Record]:
    while data := stream.read(RECORD.size * 4096):
        if len(data) % RECORD.size:
            raise ValueError("event file ends with a partial record")
        for tick, sequence, event, thread_index, argument in RECORD.iter_unpack(data):
            yield {
                "tick": tick,
                "lseq": sequence,
                "event_id": event,
                "thread_index": thread_index,
                "argument": argument,
            }


def read_event_file(path: Path) -> tuple[dict[str, int], list[Record]]:
    with path.open("rb") as stream:
        return read_header(stream), list(iter_records(stream))


def iter_events(stream: BinaryIO, warn: Callable[[str], None]) -> Iterator[Logical]:
    """After read_header, check producer order before any display sorting."""
    yield from checked_events(iter_records(stream), warn)


def checked_events(
    records: Iterable[Record], warn: Callable[[str], None], *, flight: bool = False
) -> Iterator[Logical]:
    markers = {event_id("thread_attach"), event_id("binary_dropped")}
    previous_sequence: dict[int, int] = {}
    for record in iter_logical_records(records, warn):
        thread_index = record["thread_index"]
        # The emergency fallback ring mixes producers, some with lseq=0.
        if record["event_id"] not in markers and not (flight and thread_index == 0xFFFF):
            sequence = record["lseq"]
            previous = previous_sequence.get(thread_index)
            if previous is not None and sequence <= previous:
                warn(f"thread {thread_index}: lseq {sequence} follows {previous}")
            previous_sequence[thread_index] = sequence
        yield record


def decode_event_file(path: Path) -> dict[str, Any]:
    violations: list[str] = []
    with path.open("rb") as stream:
        header = read_header(stream)
        logical_records = list(iter_events(stream, violations.append))
    attach_id = event_id("thread_attach")
    dropped_id = event_id("binary_dropped")
    thread_ids = {
        record["thread_index"]: record["argument"]
        for record in logical_records
        if record["event_id"] == attach_id
    }

    decoded: list[dict[str, Any]] = []
    for record in sorted(
        logical_records,
        key=lambda item: (
            item["tick"],
            thread_ids.get(item["thread_index"], item["thread_index"]),
            item["lseq"],
        ),
    ):
        if record["event_id"] == attach_id:
            continue
        if record["event_id"] == dropped_id:
            decoded.append({"kind": "dropped", **record, "count": record["argument"]})
            continue

        thread_index = record["thread_index"]
        sequence = record["lseq"]
        event = record["event"]
        if event is None:
            decoded.append({"kind": "unknown", **record})
            continue
        channel = tracegrammar.CHANNELS[event["channel"]]
        thread_id = thread_ids.get(thread_index, thread_index)
        arguments = dict(zip(event["arguments"], record["values"], strict=True))
        payload = " ".join(
            f"{name}={format_argument(value_format, value)}"
            for name, value_format, value in zip(
                event["arguments"], event["formats"], record["values"], strict=True
            )
        )
        verb = event["verb"]
        if verb is None:
            verb = "event"
            payload = f"event={event['key']} {payload}"
        decoded.append(
            {
                "kind": "event",
                **record,
                "event": event["key"],
                "channel": event["channel"],
                "argument_name": event["argument"],
                "arguments": arguments,
                "thread_id": thread_id,
                "time_us": record["tick"] * 1_000_000 // header["tick_frequency"],
                "text": (
                    f"{channel['prefix']}| {verb} tick={record['tick']} "
                    f"tid=0x{thread_id:08X} lseq={sequence} {payload}"
                ),
            }
        )
    return {
        "header": header,
        "thread_ids": thread_ids,
        "records": decoded,
        "sequence_violations": violations,
    }


def self_test() -> None:
    attach_id = event_id("thread_attach")
    d3d_id = event_id("d3d_boundary")
    d3d_call_id = event_id("d3d_call")
    continuation_ids = [event_id(f"continuation_{index}") for index in range(3)]
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "sample.evt"
        header = HEADER.pack(
            MAGIC,
            FILE_VERSION,
            tracegrammar.GRAMMAR_VERSION,
            RECORD_SCHEMA_VERSION,
            HEADER.size,
            10_000_000,
            RECORD.size,
            0,
        )
        records = b"".join(
            (
                RECORD.pack(1, 0, attach_id, 1, 0x1234),
                RECORD.pack(2, 2, d3d_call_id, 1, 1),
                RECORD.pack(2, 2, continuation_ids[0], 1, 2),
                RECORD.pack(2, 2, continuation_ids[1], 1, 0x10),
                RECORD.pack(2, 2, continuation_ids[2], 1, 0xD3D0BEEF),
                RECORD.pack(3, 1, d3d_id, 1, 0x20),
            )
        )
        path.write_bytes(header + records)
        result = decode_event_file(path)
        assert result["header"]["tick_frequency"] == 10_000_000
        assert result["thread_ids"] == {1: 0x1234}
        assert len(result["sequence_violations"]) == 1
        assert result["records"][0]["text"].endswith(
            "api=Clear seq=2 flags=0x00000010 marker=0xD3D0BEEF"
        )

        path.write_bytes(header + records[: -2 * RECORD.size])
        malformed = decode_event_file(path)
        assert any("partial record group" in item for item in malformed["sequence_violations"])

        path.write_bytes(header + records + b"x")
        try:
            read_event_file(path)
        except ValueError:
            pass
        else:
            raise AssertionError("partial record was accepted")

        wrap_ticks = (1 << 32) * 10
        ordering = b"".join(
            (
                RECORD.pack(1, 0, attach_id, 1, 0x2000),
                RECORD.pack(1, 0, attach_id, 2, 0x1000),
                RECORD.pack(wrap_ticks * 3, (1 << 32) + 1, d3d_id, 1, 0x11),
                RECORD.pack(wrap_ticks * 3, (1 << 32) + 1, d3d_id, 2, 0x22),
                RECORD.pack(wrap_ticks * 3 + 10, (1 << 32) + 2, d3d_id, 1, 0x33),
                RECORD.pack(wrap_ticks * 3 + 10, (1 << 32) + 2, d3d_id, 2, 0x44),
            )
        )
        path.write_bytes(header + ordering)
        ordered = decode_event_file(path)
        assert ordered["sequence_violations"] == []
        assert [item["thread_id"] for item in ordered["records"][:2]] == [0x1000, 0x2000]
        assert ordered["records"][0]["time_us"] == (wrap_ticks * 3) // 10
        assert ordered["records"][-1]["lseq"] == (1 << 32) + 2


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, nargs="?")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    if args.file is None:
        parser.error("file is required unless --self-test is used")
    try:
        result = decode_event_file(args.file)
    except (OSError, ValueError) as error:
        print(f"traceevt: error: {error}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(result, indent=2))
    else:
        for record in result["records"]:
            if record["kind"] == "event":
                print(record["text"])
            elif record["kind"] == "dropped":
                print(
                    f"TRACE| v={tracegrammar.GRAMMAR_VERSION} dropped "
                    f"tid_ix={record['thread_index']} count={record['count']}"
                )
        for violation in result["sequence_violations"]:
            print(f"TRACE| warning={violation}", file=sys.stderr)
    return 1 if result["sequence_violations"] else 0


if __name__ == "__main__":
    sys.exit(main())
