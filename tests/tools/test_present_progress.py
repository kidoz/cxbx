# SPDX-License-Identifier: MIT
"""Verify presentation cadence independently of wall-clock speed and guest launch."""

import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compare_runs
import compatibility
import present_progress
import run_title


class PresentationTests(unittest.TestCase):
    def run_data(self, count: int = 101, gap: int = 100) -> dict[str, Any]:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "run.log"
            log.write_text(
                "Initial thread starting\n"
                "VULKAN| progress count=1 tick_ms=7000 longest_ms=0\n"
                "ready\n"
                f"VULKAN| progress count={count} tick_ms=12000 longest_ms={gap}\n"
            )
            return {
                "settings": {
                    "present": {"max_gap_seconds": 2, "max_slowdown_percent": 20},
                    "checkpoints": ["ready"],
                },
                "stop_reason": "deadline",
                "end_tick_ms": 12200,
                "log": run_title.summarize_log(log, ("ready",)),
                "provenance": {"host": "test", "exe": "launcher", "xbe": "probe", "dll": "guest"},
            }

    def test_present_bins_are_relative_to_process_capture(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "run.log"
            log.write_text(
                "".join(
                    f"VULKAN| progress count={i} tick_ms={tick} longest_ms={0 if i == 1 else 1}\n"
                    for i, tick in enumerate([4999, 5000, 5999, 6000, 8999], start=1)
                )
            )
            self.assertNotIn("audio_present_bins", run_title.summarize_log(log))
            summary = run_title.summarize_log(log, audio_start_ms=5000)
            self.assertEqual(summary["audio_present_bins"], [0, 1, 3])

    def test_resumed_and_terminal_stalls(self) -> None:
        before = self.run_data()
        resumed = self.run_data(gap=3100)
        stopped = self.run_data()
        stopped["end_tick_ms"] = 15000
        self.assertEqual(present_progress.metrics(stopped)["gap_seconds"], 2.5)
        for candidate in (stopped, resumed):
            report = compare_runs.compare(before, candidate)
            self.assertEqual(report["verdict"], "different")
            self.assertIn("present_stall", report["changes"])
            self.assertEqual(compare_runs.compare(candidate, before)["verdict"], "inconclusive")
        stopped["end_tick_ms"] = 14500
        self.assertEqual(compare_runs.compare(before, stopped)["verdict"], "match")

    def test_slowdown_needs_comparable_evidence(self) -> None:
        before, after = self.run_data(), self.run_data(count=81)
        diff = compare_runs.compare(before, after)
        self.assertEqual(diff["changes"]["present_slowdown_percent"], 25)
        self.assertEqual(
            compatibility.change_label({"status": "different", "comparison": diff}), "regressed"
        )
        after["provenance"]["host"] = "another"
        self.assertEqual(compare_runs.compare(before, after)["verdict"], "inconclusive")
        del after["log"]["presents"]
        self.assertTrue(present_progress.check(after)[0])

    def test_short_or_invalid_samples_and_nonzero_exit(self) -> None:
        run = self.run_data()
        run["log"]["presents"]["last"] = 9500
        run["end_tick_ms"] = 9800
        self.assertTrue(present_progress.check(run)[0])
        present_progress.observe(run["log"], "VULKAN| progress count=5 tick_ms=9600 longest_ms=100")
        self.assertEqual(present_progress.metrics(run), {})
        run["log"]["batch_exit"] = 0xC0000005
        self.assertEqual(compare_runs.outcome(run), "guest error 0xC0000005")
        row = {"expect": "deadline", "checkpoints": ["ready"]}
        self.assertEqual(compatibility.assess(row, run), "fail")
        for invalid in ({"max_gap_seconds": 0.1}, {"max_slowdown_percent": True}, {"unknown": 1}):
            with self.assertRaises(ValueError):
                present_progress.validate(invalid)
