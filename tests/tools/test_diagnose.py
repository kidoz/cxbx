# SPDX-License-Identifier: MIT
import argparse
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import analyze_hang
import diagnose
import run_audit
import run_title


class DiagnosisTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.log = self.root / "run.log"

    def report(self, text: str) -> dict[str, Any]:
        self.log.write_text(text, encoding="utf-8")
        return {
            "schema_version": 1,
            "log": run_title.summarize_log(self.log, ("ready",)),
            "settings": {"checkpoints": ["ready"]},
            "provenance": {"exe": "x", "dll": "y", "xbe": "z", "host": "a"},
        }

    def test_media_progress_requires_trace_evidence(self) -> None:
        run = self.report("ready\n")
        (self.root / "events.evt").touch()
        for status, presents, expected in [
            ("ok", 0, True),
            ("ok", 1, False),
            ("invalid", 0, False),
        ]:
            data = dict(
                status=status, rows=[], counts=dict(media_overlay_update=3, media_present=presents)
            )
            with patch.object(diagnose.trace_report, "report", return_value=data):
                result = diagnose.diagnose(self.root, run)
            self.assertEqual(
                any("overlay updates" in f["kind"] for f in result["findings"]), expected
            )

    def test_dispatcher_findings_point_to_wait_implementation(self) -> None:
        run = self.report("ready\n")
        (self.root / "events.evt").touch()
        data = dict(
            status="ok", rows=[], counts={}, open_waits=[1], highlights={"wait fallback": {}}
        )
        with patch.object(diagnose.trace_report, "report", return_value=data):
            result = diagnose.diagnose(self.root, run)
        sources = {f["kind"]: f["source"] for f in result["findings"]}
        for kind in ("wait without observed return", "wait fallback"):
            self.assertEqual(sources[kind], "src/cxbx/src/hle/kernel/dispatcher_wait.cpp")

    def test_file_handles_short_read_and_pending(self) -> None:
        self.report(
            'FIO| open handle=1 path="a b" status=0\n'
            "FIO| dup src=1 dst=0x2 status=0\nFIO| close handle=1 status=0\n"
            'FIO| open handle=1 path="changed" status=0\n'
            "FIO| read-begin tid=9 handle=2 caller=0x11 len=0x10\n"
            "FIO| read tid=9 handle=2 len=0x10 info=0xff status=0x103 elapsed_us=5\n"
            "FIO| read-completion tid=9 handle=2 wait=0 info=3 status=0\n"
            "FIO| write handle=1 len=6 info=6 status=0 elapsed_us=12\n"
            "FIO| querydir handle=1 status=0x80000006\n"
            "FIO| read-begin tid=8 handle=1 caller=0x12 len=4\n"
        )
        data = analyze_hang.analyze(self.log)
        self.assertEqual(data["file_totals"]["short_read"], 1)
        self.assertEqual(data["file_totals"]["read_bytes"], 3)
        self.assertEqual(data["file_totals"]["write_bytes"], 6)
        self.assertEqual(data["first_file_issues"]["short_read"]["path"], "a b")
        self.assertEqual(data["read_starts"][0]["caller"], "0x12")
        self.assertEqual(data["slowest_transfer"]["path"], "changed")
        self.assertEqual(data["file_totals"]["call_us"], 17)
        self.assertFalse(data["recent_file_errors"])
        self.assertEqual(run_audit.compare_files(self.log, self.log)["verdict"], "inconclusive")

    def test_unconfirmed_completion_and_invalid_fields(self) -> None:
        self.report(
            "FIO| read handle=1 tid=2 status=0x103 len=7 info=0\n"
            "FIO| read-completion handle=1 tid=2 wait=0x102 status=0 info=2\n"
            "FIO| write handle=1 info=0x12 status=broken\n"
        )
        totals = analyze_hang.analyze(self.log)["file_totals"]
        self.assertNotIn("short_read", totals)
        self.assertEqual(totals["malformed"], 1)
        self.assertEqual(totals["unconfirmed_completion"], 1)

    def test_path_comparison_ignores_allocation_and_time(self) -> None:
        base = (
            'FIO| open handle=12 path="abc" status=0\n'
            "FIO| read handle=12 off=0x10 len=2 info=2 status=0 elapsed_us=18\n"
        )
        self.report(base)
        other = self.root / "other"
        text = base.replace("12", "0x31").replace("18", "3")
        other.write_text(text)
        self.assertEqual(run_audit.compare_files(self.log, other)["verdict"], "match")
        other.write_text(text.replace("info=2", "info=1"))
        diff = run_audit.compare_files(self.log, other)
        self.assertEqual(diff["verdict"], "different")
        self.assertEqual(diff["first_difference"]["index"], 2)
        other.write_text(text + "FIO| read handle=12 status=bad\n")
        self.assertEqual(run_audit.compare_files(self.log, other)["verdict"], "inconclusive")

    def test_watch_text_is_scoped_and_counts_observations(self) -> None:
        self.report(
            'WATCHDATA: message="prior"\n'
            "FIO| read tid=1 handle=2 status=0 info=4 len=4\n"
            "WATCHDOG: mem 0x00001000: 64616552 00000021\n"
            "WATCHDOG: mem 0x00001000: 64616552 00000021\n"
            "WATCHDOG: mem 0x00002000: 00000041\n"
            "WATCHDOG: mem 0x00001000: 64616552\n"
            "WATCHDOG: mem 0x00001000: 000000FF\n"
            "WATCHDOG: mem 0x00001000: 00000041 incomplete\n"
        )
        self.assertEqual(analyze_hang.analyze(self.log)["watch_messages"][0]["text"], "prior")
        messages = analyze_hang.analyze(self.log, 1, watch_text=0x1000)["watch_messages"]
        self.assertEqual(len(messages), 1)
        self.assertEqual(messages[0]["text"], "Read!")
        self.assertEqual(messages[0]["preceding_file_line"], 2)
        self.assertEqual(messages[0]["observations"], 2)
        self.assertEqual(messages[0]["last_line"], 4)

    def test_message_keeps_first_observed_context(self) -> None:
        run = self.report(
            "FIO| read tid=1 handle=2 status=0 info=4 len=4\n"
            "SYNC| cs-enter tid=1 cs=20 guest=0xB owner=0xA\n"
            "WATCHDATA: address=0x1000 eip=0x2000\n"
            "WATCHDATA: stack: 00123456 00000000\n"
            'WATCHDATA: message="lock mismatch"\n'
            "SYNC| cs-held  tid=1 cs=20 recursion=1\n"
            'WATCHDATA: message="lock mismatch"\n'
            "WATCHDOG: mem 0x00001000: 00000041\n"
        )
        first, second = diagnose.diagnose(self.root, run, watch_text=0x1000)["audit"][
            "watch_messages"
        ]
        self.assertEqual(first["observations"], 2)
        self.assertEqual(first["callback"]["stack_words"], ["00123456", "00000000"])
        self.assertEqual(first["preceding_transfers"][0]["line"], 1)
        self.assertEqual(first["preceding_sync"][0]["line"], 2)
        self.assertEqual(len(first["pending_locks"]), 1)
        self.assertIsNone(second["callback"])
        self.assertFalse(second["pending_locks"])

    def test_draw_and_shader_diagnostics(self) -> None:
        run = self.report(
            "DRAWFAIL| frame=x draw=2 api=Bad reason=bad\n"
            "DRAWFAIL| frame=4 draw=0 api=DrawVertices reason=execution_failed hash=99999999\n"
            "DRAWFAIL| frame=9 draw=1 api=Later reason=failed\n"
            "VSHREPLAY| version=1 hash=ABCDEF00 reason=first_draw\n"
            "VSHREPLAY| version=1 hash=ABCDEF00 reason=first_draw\n"
            "FRMPROF| frame=6.00ms transform=1.000ms vertices=128000\n"
            "FRMPROF| frame=7.00ms transform=2.000ms vertices=64000\n"
        )
        run["emulator"] = "build/src/cxbx/cxbx.exe"
        gpu = diagnose.diagnose(self.root, run)["gpu"]
        self.assertEqual(gpu["first_refused_draw"]["rerun_env"], "CXBX_D3D_DUMP_BOUND_TEXTURE=4:0")
        self.assertEqual(gpu["shader_capture_lines"], {"ABCDEF00": 4})
        self.assertEqual(
            Path(gpu["replay_argv"][0]), Path("build/tests/host/host_vsh_recompiler_test.exe")
        )
        self.assertEqual(gpu["vertex_profile"]["ns_per_vertex"], 2000)
        self.assertEqual(gpu["vertex_profile"]["mean_ms_per_frame"], 1.5)

    def test_draw_comparison_ignores_addresses_and_cutoffs(self) -> None:
        old = self.root / "old.log"
        first = "DRAW| frame=0 draw=0 DrawVertices prim=5 count=2 vsh=0xABC\n"
        second = "DRAW| frame=0 draw=1 DrawVertices prim=5 count=6\n"
        old.write_text(first + second)
        self.report(first.replace("ABC", "DEF"))
        self.assertIsNone(diagnose.compare_draws(old, self.log))
        self.report(first + second.replace("count=6", "count=7"))
        self.assertEqual(diagnose.evidence(self.log)["hle_submissions"], {"frames": 1, "draws": 2})
        diff = diagnose.compare_draws(old, self.log)
        assert diff is not None
        self.assertEqual(diff["candidate"]["draw"], 1)
        self.assertEqual(diff["candidate"]["count"], 7)

    def test_cycles_require_pending_guest_owners(self) -> None:
        cycle = (
            "SYNC| cs-enter tid=1 cs=20 guest=0xB owner=0xA\n"
            "SYNC| cs-enter tid=2 cs=30 guest=0xA owner=0xB\n"
            "SYNC| cs-enter tid=3 cs=40 guest=0xC owner=0xC\n"
            "SYNC| cs-enter tid=4 cs=50 owner=4\n"
        )
        self.report(cycle)
        locks = analyze_hang.analyze(self.log)["locks"]
        self.assertEqual([len(c) for c in locks["cycle_candidates"]], [2])
        self.report(cycle + "SYNC| cs-held  tid=2 cs=30 recursion=1\n")
        self.assertFalse(analyze_hang.analyze(self.log)["locks"]["cycle_candidates"])

    def test_prior_fault_on_exiting_thread(self) -> None:
        run = self.report(
            "Emu (0x10): Vectored exception [0xC0000005]@0x10010000\n"
            "Emu (0x10): Vectored last D3D call: BlockOnFence\n"
            "Emu (0x10): Vectored EIP = Cxbx.dll+0x10000\n"
            "Emu (0x11): Vectored exception [0xC0000005]@0x20000\n"
            "Emu (0x10): Vectored exception [0xC0000005]@0x144B9\n"
            "cxbx: batch process exited with code 3221225477.\n"
        )
        fault = diagnose.diagnose(self.root, run)["findings"][0]["evidence"]
        self.assertEqual(fault["eip"], "0x000144B9")
        (previous,) = fault["preceding_matching_faults"]
        self.assertEqual(previous["location"], "cxbx.dll+0x10000")
        self.assertEqual(previous["last_d3d_call"], "BlockOnFence")

    def test_termination_and_coverage(self) -> None:
        run = self.report(
            "Locating HLE Information for XAPI 1.0.5555...Found\n"
            "HLE| patch entry=1 addr=0x11000 redirect=0x22000\n"
            "HLE| miss entry=2\nKTRACE| UNIMPLEMENTED ordinal=42 caller=00012000\n"
            "VSH| fallback hash=AA reason=bad_state\n"
            "NVPERF| wall=5.0s raster=1.5s pusher=1.0s wait=0.1s method=0.78s\n"
            "NVPERF| wall=5.1s raster=1.0s pusher=2.0s wait=0.1s method=1.10s\n"
            "Emu (0x10): Vectored exception [0xC0000005]@0x11000\n"
            "Emu (0x11): Vectored access type=0 address=0xaa\n"
            "Emu (0x10): Vectored access type=0 address=0xcc\n"
            "cxbx: batch process exited with code 3221225477.\n"
        )
        run["shots"] = [{"saved": True, "sampled_colors": 1, "nonblack_fraction": 0.0}]
        data = diagnose.diagnose(self.root, run)
        self.assertEqual(
            data["findings"][0]["evidence"]["fault_context"], ["access type=0 address=0xcc"]
        )
        self.assertEqual(data["unimplemented_ordinals"], {"42": 1})
        self.assertEqual(data["libraries"]["XAPI 1.0.5555"]["missed_entries"], [2])
        self.assertEqual(data["gpu"]["vertex_fallbacks"], {"bad_state": 1})
        self.assertEqual(data["gpu"]["visible_samples"], 0)
        self.assertEqual(data["nv2a_profile"]["total_us"]["method"], 1880000)
        json.dumps(data, allow_nan=False)

    def test_capture_uses_frame_checksums_without_guest_breakpoint(self) -> None:
        target = self.root / "default.xbe"
        target.touch()
        args = argparse.Namespace(
            target=target,
            out=self.root,
            seconds=3,
            shots=0,
            exe=None,
            data_root=None,
            locks=True,
            gpu=True,
            watch_text=0x640620,
            checkpoint=[],
            env=[],
        )

        def fake_runner(cmd: list[str]) -> int:
            run = Path(cmd[cmd.index("--out") + 1]) / "run"
            run.mkdir()
            (run / "summary.json").write_text("{}")
            return 0

        with patch.object(run_title, "main", side_effect=fake_runner):
            folder, cmd = diagnose.capture(args)
        self.assertTrue((folder / "summary.json").is_file())
        self.assertIn("CXBX_NV2A_CRC=1", cmd)
        self.assertIn("CXBX_WATCH_MEM=640620,128", cmd)
        self.assertIn("CXBX_FENCE_DUMP=1", cmd)
        self.assertIn("CXBX_D3D_DRAW_TRACE=1", cmd)
        self.assertIn("CXBX_VSH_DRAW_CAPTURE=1", cmd)
        self.assertIn("CXBX_SYNC_TRACE=1", cmd)
        self.assertIn("nv2a", cmd)
        self.assertNotIn("CXBX_CRC_TRACE=1", cmd)
        self.assertIn("--isolated-data", cmd)
        args.data_root = self.root / "saved games"
        with patch.object(run_title, "main", side_effect=fake_runner):
            _, cmd = diagnose.capture(args)
        self.assertNotIn("--isolated-data", cmd)
        self.assertEqual(cmd[cmd.index("--data-root") + 1], str(args.data_root))

    def test_denied_launch_keeps_os_diagnostics(self) -> None:
        error = (
            "cxbx: Could not create guest process (Win32 error 5). "
            "Last NT status=0xC0000022 binary type=0 inspection error=5"
        )
        report = diagnose.diagnose(self.root, self.report(error + "\n"))
        self.assertEqual(report["outcome"], "launch failed")
        self.assertEqual(report["findings"][0]["evidence"], error)

    def test_regression_exit_codes(self) -> None:
        opts = argparse.Namespace(max_slowdown=None, thread=None)
        ok = "ready\ncxbx: batch process exited with code 0.\n"
        baseline = self.report(ok)
        for text, expected in [(ok, 0), (ok[6:], 1), ("no status", 125)]:
            result = diagnose.compare(self.root, self.root, baseline, self.report(text), opts)
            self.assertEqual(diagnose.regression(result), expected)
        other = self.report(ok)
        other["provenance"]["xbe"] = "different"
        self.assertEqual(
            diagnose.regression(diagnose.compare(self.root, self.root, baseline, other, opts)), 125
        )
        opts.max_slowdown = 10.0
        frame = "FRMPROF| frame=10ms replay=2ms (cpuDraw=1ms apply=1ms) other=8ms\n"
        a = self.report(frame * 3 + ok)
        b = self.report(frame.replace("10ms", "12ms") * 3 + ok)
        self.assertEqual(diagnose.regression(diagnose.compare(self.root, self.root, a, b, opts)), 1)
