# SPDX-License-Identifier: MIT
import copy
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import analyze_hang  # noqa: E402
import compare_runs  # noqa: E402
import compatibility  # noqa: E402
import run_title  # noqa: E402


class WorkflowTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.log = self.root / "run.log"

    def report(self, text: str) -> dict[str, Any]:
        self.log.write_text(text, encoding="utf-8")
        return {
            "schema_version": 1,
            "log": run_title.summarize_log(self.log, ("ready", "done")),
            "settings": {"checkpoints": ["ready", "done"]},
            "provenance": {"exe": "launcher", "dll": "runtime", "xbe": "image", "host": "test"},
        }

    def test_outcome_distinguishes_cleanup_and_fault(self) -> None:
        for text, state in [
            ("cxbx: Could not create guest process (Win32 error 5).", "launch failed"),
            ("Terminating Process\nbatch process exited with code 0.", "clean exit"),
            (
                "Fatal Message -> \n\nfailure\nTerminating Process\n"
                "batch process exited with code 0.",
                "fatal",
            ),
            (
                "Fatal Message -> \nXbe has rebooted : HalReturnToFirmware(2)\n"
                "batch process exited with code 0.",
                "reboot",
            ),
            ("batch process exited with code 3221225477.", "guest error 0xC0000005"),
            ("Vectored exception [0x406D1388]@0x12", "unknown"),
        ]:
            with self.subTest(text=text):
                self.assertEqual(compare_runs.outcome(self.report(text)), state)
        run = self.report("Initial thread starting.")
        run["stop_reason"] = "deadline"
        self.assertEqual(compare_runs.outcome(run), "deadline")

    def test_ordered_progress_and_frame_alignment(self) -> None:
        a = self.report(
            "ready\nNVCRC| frame=8 addr=0x1 w=64 h=64 crc=0xA\n"
            "NVDRAW| frame=5 draw=2 inline\ndone\nbatch process exited with code 0."
        )
        b = copy.deepcopy(a)
        b["provenance"]["dll"] = "different build"
        b["log"]["nv2a_crc"][0]["address"] = "0xFF"
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "match")
        b["log"]["nv2a_crc"][0]["crc32"] = "0xB"
        b["log"]["nv2a_draws_per_frame"]["5"] = 4
        b["log"]["checkpoints"].pop()
        diff = compare_runs.compare(a, b)
        self.assertEqual(diff["verdict"], "different")
        self.assertEqual(diff["first_frame"], 5)
        self.assertEqual(diff["first_missing_checkpoint"], "done")
        b["log"]["nv2a_crc"].clear()
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "inconclusive")
        self.assertEqual(self.report("done\nready\n")["log"]["checkpoints"], ["ready"])

    def test_legacy_reparse_and_bisect(self) -> None:
        run = self.report("ready\ndone\nbatch process exited with code 0.")
        self.assertEqual(compare_runs.outcome(run), "clean exit")
        (self.root / "summary.json").write_text('{"schema_version":1,"log":{}}')
        old = compare_runs.load(self.root)
        self.assertEqual(old["log"]["batch_exit"], 0)
        with (
            patch.object(sys, "argv", ["compare_runs", str(self.root), str(self.root), "--bisect"]),
            patch("builtins.print"),
        ):
            self.assertEqual(compare_runs.main(), 125)

    def test_profile_budget_and_mixed_trials(self) -> None:
        def prof(ms: int) -> dict[str, Any]:
            return self.report(
                "ready\ndone\n"
                + (
                    f"FRMPROF| frame={ms}.00ms replay=5.00ms "
                    "(cpuDraw=3.00ms apply=1.00ms) other=5.00ms\n"
                )
                * 3
                + "batch process exited with code 0."
            )

        a, b = prof(10), prof(12)
        self.assertEqual(compare_runs.compare(a, b, 20)["verdict"], "match")
        self.assertEqual(compare_runs.compare(a, b, 10)["verdict"], "different")
        b["provenance"]["host"] = "unknown"
        self.assertEqual(compare_runs.compare(a, b, 10)["verdict"], "inconclusive")
        rows = [
            dict(name="race", status="pass", outcome="deadline", timing=compare_runs.timing(a)),
            dict(name="race", status="fail", outcome="fatal", timing=compare_runs.timing(b)),
        ]
        group = compatibility.aggregate(rows)["race"]
        self.assertTrue(group["mixed"])
        self.assertEqual(group["median_frame_ms"], 11)

    def test_input_validation(self) -> None:
        self.assertEqual(compatibility.sequence([[0, 4, 255], [500, 0]], 1), "0@4,255;500@0")
        for frames in (
            [],
            [[0, 4], [0, 0]],
            [[1000, 0]],
            [[0, 65536]],
            [[0, 0, 256]],
            [[0, 0, *([0] * 8), -32769]],
        ):
            with self.assertRaises(ValueError):
                compatibility.sequence(frames, 1)

    def test_serial_batch_retains_failure_and_continues(self) -> None:
        plan = self.root / "run.toml"
        (self.root / "input.xbe").touch()
        plan.write_text(
            '[[scenario]]\nname="sample"\nxbe="input.xbe"\nrepeat=2\n'
            'expect="clean exit"\ncheckpoints=["ready","done"]\ninput=[[0,4,255]]\n'
        )
        rows = compatibility.scenarios(plan)
        report = self.report(
            "timed input injection active\nready\ndone\nbatch process exited with code 0."
        )

        def launch(argv: list[str]) -> int:
            directory = Path(argv[argv.index("--out") + 1])
            self.assertIn("--isolated-data", argv)
            if directory.name == "attempt-0001":
                raise OSError("launch failed")
            target = directory / "result"
            target.mkdir()
            (target / "summary.json").write_text(json.dumps(report))
            return 0

        with patch.object(run_title, "main", side_effect=launch), patch("builtins.print"):
            self.assertEqual(compatibility.execute(rows, self.root, Path("unused"), None, None), 2)
        result = json.loads((self.root / "batch.json").read_bytes())
        self.assertEqual([a["status"] for a in result["attempts"]], ["error", "pass"])
        self.assertTrue(result["scenarios"]["sample"]["mixed"])

    def test_compact_poll_deltas(self) -> None:
        key = "Emu (0x123): MMIO poll eip=0x1000 address=0xFD008700 width=4 left=0 right=1"
        self.log.write_text(f"{key} count=7\n{key} count=7\n{key} count=12\n")
        self.assertEqual(analyze_hang.analyze(self.log)["poll_totals"][0]["count"], 26)

    def test_hang_and_handle_tracking(self) -> None:
        event = "Emu (0x123): MMIO compare 0xFD008700 with 0x0.\n"
        self.log.write_text(
            event * 3
            + "NVCRC| frame=12\n"
            + event * 2
            + 'FIO| open handle=1 path="a file"\nFIO| dup src=1 dst=2\nFIO| close handle=1\n'
            "FIO| read handle=2 status=0x00000000\nFIO| read handle=2 status=0xC0000022\n"
        )
        report = analyze_hang.analyze(self.log, 1)
        self.assertEqual(report["repeated_polls"][0]["count"], 3)
        self.assertEqual(report["poll_totals"][0]["count"], 5)
        self.assertEqual(report["last_progress"][0]["line"], 4)
        self.assertEqual(report["read_calls"], [("a file", 1)])
        self.assertEqual(report["recent_file_errors"][0]["path"], "a file")
        self.log.write_text(
            "# tid 42: 100 samples, 10 outside waits\n  ntdll.dll+0x101010 90 90.0%  (wait)"
        )
        self.assertTrue(analyze_hang.sampler(self.log)[0]["hotspots"][0]["wait"])


if __name__ == "__main__":
    unittest.main()
