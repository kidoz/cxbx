# SPDX-License-Identifier: MIT
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compatibility
import trace_crashes
import trace_report as tr
import traceevt as evt
import tracegrammar


def header(hz: int = 1_000_000, extension: bytes = b"") -> bytes:
    return (
        evt.HEADER.pack(
            evt.MAGIC,
            evt.FILE_VERSION,
            tracegrammar.GRAMMAR_VERSION,
            evt.RECORD_SCHEMA_VERSION,
            evt.HEADER.size + len(extension),
            hz,
            evt.RECORD.size,
            0,
        )
        + extension
    )


def event(slot: int, tick: int, seq: int, name: str, *args: int) -> bytes:
    return b"".join(
        evt.RECORD.pack(
            tick, seq, evt.event_id(name if i == 0 else f"continuation_{i - 1}"), slot, value
        )
        for i, value in enumerate(args)
    )


def attach(slot: int, tid: int) -> bytes:
    return event(slot, 200, 0, "thread_attach", tid)


class TraceTests(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.path = self.root / "events.evt"
        self.old = self.root / "before.evt"
        self.prefix = header() + attach(1, 0xABC)
        self.audio = event(1, 9, 10, "audio_packet_queued", 1024)
        self.starved = event(1, 33, 1500, "audio_starved", 1000)

    def test_writer_release_race_is_bounded(self) -> None:
        self.path.write_bytes(self.prefix + self.audio)
        data = tr.report(self.path)
        with (
            patch.object(tr, "report", side_effect=[PermissionError(), data]),
            patch.object(tr.time, "sleep") as sleep,
        ):
            self.assertEqual(tr.collect(self.path)["status"], "ok")
            sleep.assert_called_once()
        with (
            patch.object(tr, "report", side_effect=PermissionError()),
            patch.object(tr.time, "sleep") as sleep,
        ):
            self.assertEqual(tr.collect(self.path)["status"], "invalid")
            self.assertEqual(sleep.call_count, 10)

    def test_header_errors_and_extension(self) -> None:
        for bad in (b"", header(0), header() + b"x", header(extension=b"extra")[:-1]):
            self.path.write_bytes(bad)
            with self.assertRaises(ValueError):
                evt.decode_event_file(self.path)
            self.assertEqual(tr.collect(self.path)["status"], "invalid")
        self.path.write_bytes(header(extension=b"future") + attach(1, 2) + self.audio)
        self.assertEqual(tr.report(self.path)["events"], 1)

    def test_continuations_across_blocks_and_legacy_decode(self) -> None:
        prefix = b"".join(event(1, i, i, "mmio_access", i) for i in range(1, 4095))
        self.path.write_bytes(self.prefix + prefix + event(1, 4100, 4100, "nv2a_method", 1, 2, 3))
        data = tr.report(self.path, limit=1, tail=True)
        self.assertEqual(data["events"], 4095)
        self.assertEqual(data["rows"][0]["arguments"], {"class": 1, "method": 2, "data": 3})
        self.assertEqual(data["status"], "ok")
        legacy = evt.decode_event_file(self.path)
        self.assertEqual(legacy["records"][-1]["arguments"], data["rows"][0]["arguments"])
        self.assertEqual(legacy["sequence_violations"], [])

    def test_bad_group_resynchronizes_unknown_and_orphan_mark_invalid(self) -> None:
        unknown = evt.RECORD.pack(2, 2, 0xFFFF, 1, 0)
        broken = event(1, 1, 1, "d3d_call", 1, 5) + unknown + self.audio
        self.path.write_bytes(self.prefix + broken + self.audio)
        data = tr.report(self.path)
        self.assertEqual(data["status"], "invalid")
        self.assertEqual(data["events"], 2)
        for message in ("malformed", "orphan", "unknown", "lseq"):
            self.assertIn(message, " ".join(data["issues"]))
        self.path.write_bytes(self.prefix + event(1, 1, 1, "nv2a_read", 1))
        self.assertIn("partial", tr.report(self.path)["issues"][0])

    def test_display_order_and_gap(self) -> None:
        self.path.write_bytes(
            self.prefix
            + attach(2, 3)
            + self.audio
            + self.starved
            + event(2, 9, 8, "sync_wait_timeout", 12)
            + event(2, 10, 9, "sync_wait_satisfied", 55)
        )
        data = tr.report(self.path, limit=2)
        self.assertEqual(data["status"], "ok")
        self.assertEqual(data["dropped"], 0)
        self.assertEqual([r["thread_index"] for r in data["rows"]], [2, 1])
        self.assertEqual(data["highlights"]["longest wait"]["arguments"], {"elapsed_ms": 55})
        self.assertEqual(data["highlights"]["first audio_starved"]["time_us"], 24)
        self.assertEqual(tr.report(self.path, tr.Selection(channel="audio"))["selected"], 2)
        self.assertEqual(tr.report(self.path, tr.Selection(event="audio_starved"))["selected"], 1)
        self.assertEqual(tr.report(self.path, tail=True, limit=1)["rows"][0]["lseq"], "1500")

    def test_pair_only_on_same_slot_api_and_sequence(self) -> None:
        self.path.write_bytes(
            header(10_000_000)
            + attach(1, 2)
            + attach(2, 3)
            + event(1, 10, 1, "d3d_call", 1, 1, 0, 0)
            + event(2, 11, 1, "d3d_return", 1, 1, 0)
            + event(1, 20, 2, "d3d_return", 1, 2, 0)
            + event(1, 50, 3, "d3d_return", 1, 1, 0x80000001)
            + event(1, 51, 4, "d3d_call", 1, 4, 0, 0)
        )
        data = tr.report(self.path)
        self.assertEqual(data["d3d_pairs"], 1)
        self.assertEqual(data["d3d_unpaired"], 3)
        hit = data["highlights"]["first failed HRESULT"]
        self.assertEqual(hit["duration_us"], 4)
        self.assertIn("api=Clear", hit["display"])

    def test_window_keeps_local_sequence_exact(self) -> None:
        seq = 2**63 + 17
        self.path.write_bytes(
            self.prefix + self.audio + self.starved + event(1, 55, seq, "mmio_access", 123)
        )
        for needle in ("audio_starved", "1500"):
            data = tr.report(self.path, tr.Selection(1), around=needle, limit=3)
            self.assertEqual(data["focus"], 1)
            self.assertEqual(data["rows"][2]["lseq"], str(seq))
        with self.assertRaises(ValueError):
            tr.report(self.path, tr.Selection(1), around="none")
        with self.assertRaises(ValueError):
            tr.report(self.path, around="audio_starved")

    def test_diff_ignores_clock_thread_and_lseq_but_checks_typed_values(self) -> None:
        self.old.write_bytes(
            header()
            + attach(3, 27)
            + event(3, 1, 1, "audio_packet_queued", 1024)
            + event(3, 2, 2, "audio_starved", 999)
        )
        self.path.write_bytes(self.prefix + self.audio + self.starved)
        view = tr.Selection(1)
        data = tr.report(self.path, view, baseline=self.old, baseline_thread=3, limit=1)
        diff = data["comparison"]
        self.assertEqual(diff["verdict"], "different")
        self.assertEqual(diff["first_difference"], 2)
        self.assertEqual(data["rows"][0]["event"], "audio_starved")
        match = tr.report(
            self.path, view, baseline=self.old, baseline_thread=3, ignore=("played_bytes",)
        )
        self.assertEqual(match["comparison"]["verdict"], "match")
        empty = tr.report(self.path, view, baseline=self.old)
        self.assertEqual(empty["comparison"]["verdict"], "inconclusive")
        with self.assertRaises(ValueError):
            tr.report(self.path, baseline=self.old)

    def test_shorter_trace_and_late_loss_outside_filter(self) -> None:
        self.old.write_bytes(self.prefix + self.audio + self.starved)
        self.path.write_bytes(self.prefix + self.audio)
        view = tr.Selection(1)
        data = tr.report(self.path, view, baseline=self.old)
        self.assertEqual(data["comparison"]["first_difference"], 2)
        self.assertEqual(data["focus"], len(data["rows"]))
        for slot in (1, 65535):
            self.path.write_bytes(
                self.prefix + self.audio + event(slot, 77, 0, "binary_dropped", 5)
            )
            data = tr.report(self.path, view, baseline=self.old)
            self.assertEqual(data["status"], "lossy")
            self.assertEqual(data["dropped_by_thread"], {slot: 5})
            self.assertEqual(data["comparison"]["verdict"], "inconclusive")

    def test_cli_outputs_and_exit_codes(self) -> None:
        self.old.write_bytes(self.prefix + self.audio + self.starved)
        self.path.write_bytes(self.prefix + self.audio)
        html = self.root / "window.html"
        output = self.root / "report.json"
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(
                tr.main([str(self.root), "--html", str(html), "--json", str(output)]), 0
            )
            self.assertEqual(
                tr.main([str(self.path), "--thread", "1", "--compare", str(self.old)]), 1
            )
            self.assertEqual(tr.main([str(self.path), "--thread", "8"]), 2)
            self.assertEqual(tr.main([str(self.path), "--json", str(self.path)]), 2)
        self.assertEqual(self.path.read_bytes(), self.prefix + self.audio)
        data = json.loads(output.read_text())
        self.assertEqual(data["rows"][0]["thread_id"], 0xABC)
        data["file"] = "</script><script>alert(1)</script>"
        tr.save_html(data, html)
        text = html.read_text(encoding="utf-8")
        self.assertNotIn(data["file"], text)
        self.assertNotIn("__REPORT__", text)

    def test_capture_setup_and_status(self) -> None:
        env = {"CXBX_TRACE": " audio,MMIO "}
        self.assertEqual(tr.configure(env, self.root, {*tr.PRESETS["gpu"], "sync"}), self.path)
        self.assertEqual(env["CXBX_TRACE"], "audio,d3d,mmio,nv2a,sync")
        self.assertEqual(env["CXBX_TRACE_EVT_FILE"], str(self.path))
        self.assertEqual(tr.collect(self.path)["status"], "missing")
        self.path.write_bytes(self.prefix)
        self.assertEqual(tr.collect(self.path)["status"], "empty")
        self.path.write_bytes(header() + self.audio)
        self.assertEqual(tr.collect(self.path)["status"], "invalid")
        self.path.write_bytes(self.prefix + self.audio)
        self.assertEqual(tr.collect(self.path, {"sync"})["status"], "empty")
        summary = tr.collect(self.path, {"audio"})
        self.assertEqual(summary["status"], "ok")
        self.assertTrue((self.root / summary["report"]).is_file())

    def test_scenario_trace_quality(self) -> None:
        plan = self.root / "plan.toml"
        (self.root / "test.xbe").touch()
        body = '[[scenario]]\nname="test"\nxbe="test.xbe"\ncheckpoints=["ready"]\n'
        plan.write_text(body + 'trace="gpu"\n')
        row = compatibility.scenarios(plan)[0]
        self.assertIn("--trace-preset", row["argv"])
        run = {"log": {"checkpoints": ["ready"], "guest_started": True}, "stop_reason": "deadline"}
        self.assertEqual(compatibility.assess(row, run), "inconclusive")
        for quality in ("empty", "lossy", "invalid", "ok"):
            result = compatibility.assess(row, {**run, "trace": {"status": quality}})
            self.assertEqual(result, "pass" if quality == "ok" else "inconclusive")
        plan.write_text(body + 'trace="invalid"\n')
        with self.assertRaises(ValueError):
            compatibility.scenarios(plan)

    def test_across_threads_finds_nearest_by_tick_not_drain_order(self) -> None:
        self.path.write_bytes(
            self.prefix
            + attach(2, 77)
            + self.audio
            + self.starved
            + event(1, 150, 1501, "audio_packet_completed", 1)
            + event(2, 32, 1, "sync_wait_timeout", 11)
            + event(2, 34, 2, "media_present", 1)
        )
        data = tr.report(self.path, tr.Selection(1), around="1500", across_threads=True, limit=3)
        self.assertEqual(data["focus"], 1)
        self.assertEqual([r["tick"] for r in data["rows"]], ["32", "33", "34"])

    def test_flight_snapshot_uses_registry_and_excludes_guest_lines(self) -> None:
        log = self.root / "run.log"
        text = (
            "TRACE| v=2 start qpc_hz=10000000\n"
            "XT| FLIGHT| tick=8 tid_ix=2 lseq=1 event=5 arg=0x00000000\n"
            "FLIGHT| tick=10 tid_ix=2 lseq=345 event=5 arg=0xC0000005\n"
            "FLIGHT| tick=11 tid_ix=65535 lseq=0 event=1 arg=0x00000012\n"
            "FLIGHT| tick=12 tid_ix=65535 lseq=0 event=1 arg=0x00000013\n"
            "FLIGHT| tick=40 tid_ix=1 lseq=1 event=14 arg=0x00001234\n"
            "FLIGHT| tick=40 tid_ix=1 lseq=1 event=8 arg=0xFFFFFFFF\n"
        )
        log.write_text(text + "FLIGHT| fallback_dropped=0\n")
        data = tr.report(log, flight=True)
        self.assertEqual(data["status"], "ok")
        self.assertEqual(data["events"], 4)
        self.assertEqual(data["span_us"], 3)
        self.assertEqual(data["rows"][-1]["arguments"], {"offset": 4660, "value": 4294967295})
        self.assertEqual(data["highlights"]["first exception"]["display"], "code=0xC0000005")
        log.write_text(text + "FLIGHT| fallback_dropped=42\n")
        self.assertEqual(tr.report(log, flight=True)["dropped"], 42)
        log.write_text(text)
        self.assertEqual(tr.report(log, flight=True)["status"], "invalid")
        log.write_text(text + text)
        with self.assertRaises(ValueError):
            tr.report(log, flight=True)
        with self.assertRaises(ValueError):
            tr.report(log, flight=True, baseline=log)

    def test_select_latest_numbered_snapshot_and_partial_tail(self) -> None:
        banner = "TRACE| v=2 start qpc_hz=1000000\n"
        start = "FLIGHT| tick=7 tid_ix=1 lseq=1 event=5 arg=0x406D1388\n"
        late = "FLIGHT| tick=38 tid_ix=2 lseq=4 event=5 arg=0xC0000005\n"
        end = "FLIGHT| fallback_dropped=0\n"
        text = banner + start + end + late + "XT| unrelated\n" + start + end
        self.path.write_text(text)
        result = tr.report(self.path, flight=True)
        self.assertEqual(result["snapshot"]["exception"], "0xC0000005")
        self.assertEqual(result["snapshot"]["number"], 2)
        self.assertEqual(result["events"], 2)
        self.assertEqual(result["status"], "ok")
        self.assertEqual(tr.report(self.path, flight=True, dump="1")["events"], 1)
        with self.assertRaises(ValueError):
            tr.report(self.path, flight=True, dump="3")
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(tr.main([str(self.path), "--flight", "--list-dumps"]), 0)
        self.assertIn("dump=2", output.getvalue())
        self.path.write_text(text + late)
        self.assertEqual(tr.report(self.path, flight=True)["status"], "invalid")
        self.path.write_text(text + banner + late + end)
        with self.assertRaises(ValueError):
            tr.report(self.path, flight=True)
        self.assertEqual(tr.report(self.path, flight=True, session=2)["events"], 1)

    def test_trigger_requires_complete_marker_sequence_and_matching_event(self) -> None:
        armed = event(0, 0, 1, "capture_armed", 1, 1024, 256)
        hit = event(0, 33, 2, "capture_hit", 1)
        end = event(0, 99, 3, "capture_end", 0)
        self.path.write_bytes(self.prefix + armed + end)
        self.assertEqual(tr.report(self.path)["status"], "not_triggered")
        self.path.write_bytes(self.prefix + armed + self.audio + hit + self.starved + end)
        data = tr.report(self.path)
        self.assertEqual(data["status"], "ok")
        self.assertEqual(data["trigger"]["position"], 2)
        self.assertEqual(data["events"], 2)
        self.assertEqual(data["highlights"]["capture trigger"]["lseq"], "1500")
        self.assertEqual(tr.collect(self.path, {"audio"}, "nv2a_method")["status"], "invalid")
        for group in [
            armed + hit + self.starved,
            armed + self.audio + end,
            hit + self.starved + end,
            armed + hit + self.audio + end,
            armed + end + self.audio,
            armed + hit + end,
        ]:
            self.path.write_bytes(self.prefix + group)
            self.assertEqual(tr.report(self.path)["status"], "invalid")

    def test_wait_lifetime_and_nested_poll(self) -> None:
        self.path.write_bytes(
            self.prefix
            + event(1, 10, 1, "wait_begin", 1, 1, 1, 123)
            + event(1, 15, 2, "wait_begin", 2, 3, 2, 100)
            + event(1, 20, 3, "wait_end", 2, 2, 0x102, 0xFFFFFFFF)
            + event(1, 44, 4, "wait_begin", 1, 4, 1, 124)
            + event(1, 55, 5, "wait_end", 4, 3, 0, 0xFFFFFFFF)
        )
        data = tr.report(self.path)
        self.assertEqual(
            data["lifetimes"], {"poll_timeout": 1, "wait_begin_only": 1, "unknown_fallback": 1}
        )
        self.assertEqual(data["highlights"]["wait without end"]["lseq"], "1")
        self.assertEqual(data["rows"][2]["duration_us"], 5)
        self.assertEqual(data["durations_us"]["wait_poll"]["total"], 5)
        self.assertNotIn("wait timeout", data["highlights"])

    def test_wait_object_at_capture_end(self) -> None:
        self.path.write_bytes(
            self.prefix
            + event(1, 10, 1, "wait_begin", 1, 1, 1, 123)
            + event(1, 15, 2, "wait_object", 1, 0, 2, 0x81)
        )
        data = tr.report(self.path)
        self.assertEqual(data["open_waits"][0]["objects"], [dict(index=0, type=2, address=0x81)])
        self.assertFalse(data["durations_us"])

    def test_audio_refill_uses_generation_and_capture_clock(self) -> None:
        self.path.write_bytes(
            self.prefix
            + attach(2, 7)
            + event(2, 150, 1, "audio_submit", 7, 4, 1024, 1)
            + event(1, 10, 1, "audio_underrun", 7, 128, 0, 0)
            + event(1, 20, 2, "audio_submit", 8, 1, 128, 1)
            + event(1, 30, 3, "audio_underrun", 8, 128, 0, 0)
        )
        result = tr.collect(self.path, {"audio"})
        self.assertEqual(
            result["audio_gaps"],
            [
                {"stream": 7, "drain_tick": "10", "refill_us": 140},
                {"stream": 8, "drain_tick": "30", "refill_us": None},
            ],
        )
        self.assertEqual(result["lifetimes"]["audio_refilled"], 1)
        self.assertEqual(result["lifetimes"]["audio_no_refill_observed"], 1)
        self.assertEqual(result["audio_refill_us"], {"count": 1, "total": 140, "maximum": 140})

    def test_audio_cross_thread_order_equal_sizes_and_reused_packet_numbers(self) -> None:
        self.path.write_bytes(
            self.prefix
            + attach(2, 7)
            + event(2, 40, 1, "audio_finish", 2, 1, 512, 0x80004004)
            + event(2, 50, 2, "audio_finish", 1, 1, 512, 0)
            + event(1, 10, 1, "audio_submit", 1, 1, 512, 1)
            + event(1, 20, 2, "audio_submit", 2, 1, 512, 1)
            + event(1, 30, 3, "audio_submit", 1, 2, 512, 2)
            + event(1, 60, 4, "audio_finish", 1, 2, 512, 0x80004005)
            + event(1, 70, 5, "audio_submit", 1, 3, 512, 1)
        )
        data = tr.report(self.path)
        self.assertEqual(
            data["lifetimes"],
            {
                "packet_flushed": 1,
                "packet_completed": 1,
                "packet_failed": 1,
                "audio_submit_only": 1,
            },
        )
        self.assertEqual(
            [r["duration_us"] for r in data["rows"] if "duration_us" in r], [20, 40, 30]
        )
        self.assertEqual(data["durations_us"]["packet_completed"]["maximum"], 40)

    def test_perfetto_preserves_submicrosecond_wait_and_exact_ticks(self) -> None:
        origin = 2**60
        self.path.write_bytes(
            header(10_000_000)
            + attach(1, 42)
            + event(1, origin, 1, "wait_begin", 1, 3, 1, 123)
            + event(1, origin + 4, 2, "sync_wait_timeout", 0)
            + event(1, origin + 5, 3, "wait_end", 1, 2, 0x102, 0xFFFFFFFF)
        )
        data = tr.report(self.path)
        self.assertNotIn("first sync_wait_timeout", data["highlights"])
        output = self.root / "chrome.json"
        tr.save_perfetto(data, output)
        events = json.loads(output.read_bytes())["traceEvents"]
        duration = next(e for e in events if e["ph"] == "X")
        self.assertEqual(duration["dur"], 0.5)
        self.assertEqual(duration["ts"], 0)
        self.assertEqual(duration["tid"], 1)
        self.assertEqual(duration["args"]["tick"], str(origin + 5))

    def test_crash_groups_require_matching_exit_and_image(self) -> None:
        for i in range(5):
            folder = self.root / str(i)
            folder.mkdir()
            code = 0 if i == 4 else 0xC0000005
            addr = 0x1000 * (i + 1)
            summary = {
                "title_id": "00000001",
                "provenance": {"xbe": "b" if i == 2 else "a"},
                "log": {"batch_exit": code},
            }
            (folder / "summary.json").write_text(json.dumps(summary))
            (folder / "run.log").write_text(
                f"Emu (0x4): Vectored exception [0xC0000005]@0x{addr:X}\n"
                "Emu (0x5): Vectored EIP = wrong.dll+0x101\n"
                "Emu (0x4): Vectored EIP = HOST.dll+0x33\n"
                f"UNHANDLED| code=0xC0000005 eip=0x{addr:X}\n"
                if i != 3
                else "Emu (0x4): Vectored exception [0x406D1388]@0x1111\n"
            )
        grouped = trace_crashes.group(self.root)
        self.assertEqual(grouped["errors"], [])
        self.assertEqual([g["count"] for g in grouped["groups"]], [2, 1])
        self.assertEqual(grouped["groups"][0]["location"], "host.dll+0x33")

    def test_guest_symbols_stay_within_image_and_section(self) -> None:
        path = self.root / "symbols.txt"
        path.write_text(
            "title_id 0x00000001 base 0x1000 image_size 0x200\n"
            "section .text 0x1000..0x1100\nsymbol Setup 0x1001\n"
            "hle-hook Foo entry=8 addr=0x1008\n"
        )
        self.assertEqual(
            trace_crashes.guest_location(path, 0x1004, "00000001"), (".text+0x4", "near Setup+0x3")
        )
        self.assertEqual(trace_crashes.guest_location(path, 0x1008, "00000001")[1], "Foo entry 8")
        self.assertIsNone(trace_crashes.guest_location(path, 0x1008, "00000002")[1])
        self.assertIsNone(trace_crashes.guest_location(path, 0x1100, "00000001")[1])
