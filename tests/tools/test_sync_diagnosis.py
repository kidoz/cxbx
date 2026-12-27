# SPDX-License-Identifier: MIT
import argparse
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from test_nv2a_capture import build_pgraph_capture
from test_trace_report import attach, event, header

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import diagnose
import trace_report as tr
import trace_sync
import traceevt
import tracegrammar


def operation(
    slot: int,
    seq: int,
    name: str,
    caller: int,
    resources: list[int],
    *,
    status: int = 0,
    stage: int = 4,
    base: int = 100,
    flags: int = 0,
) -> bytes:
    codes = tracegrammar.VALUE_SETS["sync_op"]["values"]
    op = next(k for k, v in codes.items() if v == name)
    rows = event(slot, seq, seq, "nt_begin", op, caller, len(resources), flags)
    for i, resource in enumerate(resources):
        number = seq + 1 + i
        rows += event(slot, number, number, "nt_operand", seq, i, base + i, resource)
    end = seq + len(resources) + 1
    return rows + event(slot, end, end, "nt_end", seq, stage, status, len(resources))


START = event(0, 0, 1, "sync_start", 1)
END = event(0, 999, 2, "sync_complete", 1)


def capture(slot: int = 1, base: int = 50, *, signal: int | None = 1) -> bytes:
    objects = [base, base + 1]
    result = header() + START + attach(slot, 123 + slot)
    for i, resource in enumerate(objects):
        result += operation(
            slot, i * 3 + 1, "create_event", 300 + i, [resource], stage=5, base=resource + 1
        )
    if signal is not None:
        result += operation(slot, 7, "set_event", 700, [objects[signal]], base=base + signal + 1)
    result += operation(slot, 10, "wait_multiple", 800, objects, base=base + 1, status=258)
    result += operation(
        slot,
        14,
        "wait_multiple",
        900,
        objects,
        base=base + 1,
        flags=1,
        status=258 if signal is None else signal,
    )
    return result + END


class SyncDiagnosisTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.old = Path(temp.name) / "old"
        self.new = Path(temp.name) / "new"
        for root in (self.old, self.new):
            root.mkdir()
            (root / "run.log").write_text("ready\n")
        self.before = self.old / "events.evt"
        self.after = self.new / "events.evt"
        self.before.write_bytes(capture())

    def test_earlier_signal_and_stable_creation_identity(self) -> None:
        for index, why in [
            (None, "operation missing in candidate"),
            (0, "different target object"),
            (1, None),
        ]:
            self.after.write_bytes(capture(2, 100, signal=index))
            diff = tr.sync_files(self.before, self.after)
            self.assertEqual(diff["verdict"], "different" if why else "match")
            self.assertEqual(diff.get("reason"), why)
            if why:
                self.assertEqual((diff["op"], diff["caller"]), ("set_event", "0x000002BC"))
                self.assertEqual(diff["changed_wait"]["caller"], "0x00000384")
            data = tr.report(self.after, tr.Selection(2), baseline=self.before, baseline_thread=1)
            self.assertEqual(data["comparison"]["sync_comparison"], diff)
            self.assertEqual(data["comparison"]["verdict"], "different")
            self.assertFalse(traceevt.decode_event_file(self.after)["sequence_violations"])

    def test_limited_history_never_proves_missing_signal(self) -> None:
        source = capture(signal=None)
        for data in [
            source[: -len(END)],
            source.replace(START, b""),
            source.replace(END, event(1, 111, 0, "binary_dropped", 1) + END),
            source + event(1, 99, 99, "nt_begin", 1, 2, 3, 4),
            self.before.read_bytes()[:-25],
        ]:
            self.after.write_bytes(data)
            self.assertEqual(tr.sync_files(self.before, self.after)["verdict"], "inconclusive")
        with patch.object(trace_sync, "MAX_CALLS", 1):
            self.assertIn("operation tracking full", tr.report(self.before)["sync"]["limitations"])

    def test_cross_thread_alias_history_and_nested_wait(self) -> None:
        self.after.write_bytes(
            header()
            + START
            + attach(2, 42)
            + attach(1, 7)
            + event(2, 4, 1, "nt_begin", 11, 120, 1, 1)
            + event(2, 4, 2, "nt_operand", 1, 0, 88, 7)
            + operation(2, 3, "wait_single", 121, [7], status=258)
            + operation(1, 1, "create_event", 91, [7], stage=5)
            + operation(1, 4, "duplicate", 92, [7, 7], stage=5)
            + operation(1, 8, "close", 93, [7], stage=6)
            + operation(1, 11, "set_event", 94, [7], base=88)
            + operation(1, 14, "create_event", 95, [8], stage=5, base=88)
            + operation(1, 17, "set_event", 96, [8], base=88)
            + operation(1, 20, "set_event", 97, [0], stage=2, status=0xC0000008)
            + END
        )
        sync = tr.report(self.after)["sync"]
        self.assertEqual(sync["first_failures"][0]["stage"], "lookup")
        self.assertEqual(len(sync["open_waits"]), 1)
        attempts = sync["open_waits"][0]["history"][0]["signal_attempts"]
        self.assertEqual([(a["thread"], a["lseq"]) for a in attempts], [(1, "11")])
        self.assertIn("unfinished calls", sync["limitations"])

    def test_ambiguous_creator_and_corrupt_operands(self) -> None:
        for extra in [
            attach(2, 40) + operation(2, 1, "create_event", 300, [400], stage=5),
            event(1, 30, 30, "nt_begin", 11, 33, 1, 0) + event(1, 31, 31, "nt_end", 30, 4, 0, 0),
        ]:
            self.after.write_bytes(capture().replace(END, extra + END))
            self.assertEqual(tr.sync_files(self.before, self.after)["verdict"], "inconclusive")

    def test_zero_and_repeated_lifetime_ids_cannot_establish_a_match(self) -> None:
        for identity in (0, 50):
            damaged = capture().replace(
                END, operation(1, 21, "create_event", 901, [identity], stage=5) + END
            )
            self.before.write_bytes(damaged)
            self.after.write_bytes(damaged)
            self.assertEqual(tr.sync_files(self.before, self.after)["verdict"], "inconclusive")

    def test_audio_delivery_and_perfetto_flow(self) -> None:
        self.after.write_bytes(
            header()
            + attach(1, 2)
            + attach(2, 3)
            + event(2, 21, 1, "audio_finish", 7, 1, 99, 0)
            + event(2, 22, 2, "audio_delivery", 7, 1, 5, 0)
            + event(1, 12, 1, "audio_submit", 7, 1, 99, 1)
            + event(1, 13, 2, "audio_delivery", 8, 1, 2, 0)
        )
        data = tr.report(self.after)
        self.assertEqual(data["sync"]["failed_delivery"][0]["stream"], 7)
        self.assertEqual(data["sync"]["open_callbacks"][0]["stream"], 8)
        out = self.new / "out.json"
        tr.save_perfetto(data, out)
        flow = [r for r in json.loads(out.read_bytes())["traceEvents"] if r["ph"] in ("s", "f")]
        self.assertEqual([(r["ph"], r["tid"]) for r in flow], [("s", 1), ("f", 2)])
        self.assertEqual(flow[0]["id"], flow[1]["id"])

    def test_flight_requires_unique_matching_pair_on_one_producer(self) -> None:
        log = self.new / "run.log"
        text = (
            "TRACE| v=2 start qpc_hz=1000000\n"
            "FLIGHT| tick=7 tid_ix=1 lseq=1 event=1 arg=0x00000011\n"
            "FLIGHT| tick=8 tid_ix=2 lseq=1 event=1 arg=0x00000022\n"
            "FLIGHT| tick=9 tid_ix=1 lseq=2 event=43 arg=0x00012345\n"
            "FLIGHT| tick=10 tid_ix=1 lseq=3 event=5 arg=0xC0000005\n"
        )
        log.write_text(text + "FLIGHT| fallback_dropped=0\n")
        info = tr.fault_history(log, 0xC0000005, 0x12345)
        assert info
        self.assertEqual([r["thread_index"] for r in info["records"]], [1])
        self.assertIsNone(tr.fault_history(log, 0xC0000005, 0x11111))
        log.write_text(
            text
            + text[text.index("FLIGHT| tick=9") :].replace("tid_ix=1", "tid_ix=2")
            + "FLIGHT| fallback_dropped=0\n"
        )
        self.assertIsNone(tr.fault_history(log, 0xC0000005, 0x12345))

    def test_diagnosis_combines_frame_and_operation_evidence(self) -> None:
        self.after.write_bytes(capture(2, 100, signal=0))
        run = dict(
            settings={"checkpoints": ["ready"]},
            log={"checkpoints": ["ready"]},
            provenance=dict(xbe="x", exe="y", dll="z"),
            pushbuffer_capture=dict(target_frame=0, complete=True),
        )
        build_pgraph_capture(self.old / "frame00000.nv2acap")
        build_pgraph_capture(self.new / "frame00000.nv2acap", 1)
        args = argparse.Namespace(thread=None, max_slowdown=None)
        result = diagnose.compare(self.old, self.new, run, run, args)
        self.assertEqual(result["sync_comparison"]["reason"], "different target object")
        self.assertEqual(result["graphics"]["verdict"], "different")
        self.assertTrue(result["graphics"]["first_divergence"])
        divergence = result["graphics"]["pgraph"]["first_divergence"]
        self.assertEqual(divergence["index"], 0)
        self.assertEqual(
            divergence["state_diff"]["changes"],
            [dict(field="method 0x0304", baseline=0, candidate=1)],
        )
        self.assertEqual(
            diagnose.compare_graphics(self.old, self.new, run, run, 3)["verdict"], "inconclusive"
        )
        wrong = {**run, "provenance": dict(xbe="wrong")}
        result = diagnose.compare(self.old, self.new, run, wrong, args)
        for key in ["graphics", "sync_comparison"]:
            self.assertEqual(result[key]["verdict"], "inconclusive")
