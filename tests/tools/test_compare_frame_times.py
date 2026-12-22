# SPDX-License-Identifier: MIT
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compare_frame_times as times


def frame(i: int, wall: int) -> str:
    return (
        f"VULKAN| profile v=1 frame={i} wall={wall} draw=310 texture=240 wait=1000 "
        "acquire=3 present=110 gpu=300 draws=2 uploads=1 bytes=800 submits=1 reads=0\n"
    )


def batch(folder: Path, costs: dict[str, list[int]]) -> Path:
    attempts = []
    for name, durations in costs.items():
        for number, duration in enumerate(durations, 1):
            trial = folder / f"{name}-{number}"
            trial.mkdir(parents=True)
            data = {
                "schema_version": 1,
                "scenario": name,
                "settings": {"seconds": 2, "checkpoints": ["ready"]},
                "provenance": {"host": "H", "xbe": name, "exe": folder.name, "dll": folder.name},
                "log": {"checkpoints": ["ready"], "batch_exit": None},
                "stop_reason": "deadline",
                "guest_found": True,
            }
            (trial / "summary.json").write_text(json.dumps(data))
            (trial / "run.log").write_text(
                frame(0, 0) + frame(1, 1000000) + "".join(frame(i, duration) for i in range(2, 103))
            )
            attempts.append(
                {
                    "name": name,
                    "attempt": number,
                    "status": "pass",
                    "summary": f"{trial.name}/summary.json",
                }
            )
    path = folder / "batch.json"
    path.write_text(json.dumps({"schema_version": 1, "attempts": attempts}))
    return path


class FrameComparisonTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.old = batch(root / "old", {"a": [10000, 10000], "b": [15000]})
        self.new = batch(root / "new", {"b": [12000], "a": [10000, 14000]})

    def compare(self, budget: float | None = None) -> dict[str, Any]:
        return times.compare(self.old, self.new, 1000000, 2000000, 40, budget)

    def test_paired_runs_and_warmup(self) -> None:
        report = self.compare(10)
        a, b = report["scenarios"]
        self.assertEqual(a["name"], "a")
        self.assertEqual(a["attempts"][0]["baseline"]["frames"], 100)
        self.assertEqual(a["attempts"][0]["baseline"]["gpu_samples"], 100)
        self.assertEqual(a["metrics"]["mean_ms"]["candidate"], 12)
        self.assertEqual(a["cost_medians"]["wait"]["candidate"], 1)
        self.assertEqual(a["cost_medians"]["draws"]["baseline"], 2)
        self.assertIsNone(a["cost_medians"]["transform"]["baseline"])
        self.assertEqual(a["regressions"], ["mean_ms", "p95_ms"])
        self.assertEqual(b["regressions"], [])
        self.assertFalse(self.compare()["scenarios"][0]["regressions"])
        self.assertFalse(self.compare(20)["scenarios"][0]["regressions"])

    def test_scanout_resolution_is_part_of_the_workload(self) -> None:
        a = dict(
            frame=22, draws=0, uploads=0, bytes=0, reads=0, scanout_width=640, scanout_height=480
        )
        b = dict(a, scanout_width=720)
        difference = times.workload([a], [b])["first_difference"]
        self.assertEqual(difference, {"frame": 22, "changes": {"scanout_width": [640, 720]}})

    def test_texture_costs_across_attempts(self) -> None:
        for n in (1, 2):
            path = self.new.parent / f"a-{n}" / "run.log"
            path.write_text(
                frame(0, 0)
                + "".join(
                    f"VKTEXCOST| v=1 frame={i} hits=2 cold=0 changed=1 uncached=0 "
                    f"reuploads=0 superseded={n} indexed=0 palette_changes=0 "
                    "drains=0 decode=0 copy=20\n" + frame(i, 10000)
                    for i in range(1, 202)
                )
            )
            costs = self.compare()["scenarios"][0]["cost_medians"]
            self.assertEqual(costs["bytes"]["baseline"], 800)
            self.assertIsNone(costs["superseded"]["baseline"])
            if n == 1:
                self.assertIsNone(costs["superseded"]["candidate"])
            else:
                self.assertEqual(costs["superseded"]["candidate"], 1.5)
                self.assertEqual(costs["copy"]["candidate"], 0.02)
                self.assertEqual(costs["drains"]["candidate"], 0)

    def test_inputs(self) -> None:
        path = self.new.parent / "a-2" / "summary.json"
        original = json.loads(path.read_bytes())
        for field in ("host", "xbe", "dll", "exe"):
            changed = {**original, "provenance": {**original["provenance"], field: "other"}}
            path.write_text(json.dumps(changed))
            with self.assertRaises(ValueError):
                self.compare()
        path.write_text(json.dumps({**original, "environment_overrides": {"CXBX_X": "1"}}))
        with self.assertRaises(ValueError):
            self.compare()
        path.write_text(json.dumps({**original, "stop_reason": "visible"}))
        with self.assertRaises(ValueError):
            self.compare()

        changed = {**original, "log": {**original["log"], "checkpoints": ["wrong"]}}
        path.write_text(json.dumps(changed))
        with self.assertRaises(ValueError):
            self.compare()

    def test_p95_regression_with_equal_means(self) -> None:
        # Keep each ten-frame block at 100 ms while making one frame slower.
        for n in (1, 2):
            path = self.new.parent / f"a-{n}" / "run.log"
            path.write_text(
                frame(0, 0)
                + frame(1, 1000000)
                + "".join(frame(i, 19000 if i % 10 == 0 else 9000) for i in range(2, 102))
            )
        a = self.compare(10)["scenarios"][0]
        self.assertEqual(a["metrics"]["mean_ms"]["change_percent"], 0)
        self.assertEqual(a["regressions"], ["p95_ms"])

    def test_isolated_stall_and_missing_gpu_time(self) -> None:
        path = self.new.parent / "a-1" / "run.log"
        path.write_text(
            frame(0, 0)
            + frame(1, 1000000)
            + frame(2, 230000).replace("gpu=300", "gpu=-1")
            + "".join(frame(i, 10000) for i in range(3, 103))
        )
        attempt = self.compare()["scenarios"][0]["attempts"][0]["candidate"]
        self.assertEqual(attempt["gpu_samples"], attempt["frames"] - 1)
        worst = attempt["worst"]
        self.assertEqual((worst["line"], worst["frame"]), (3, 2))
        self.assertEqual(worst["costs"]["wall"], 230)
        self.assertIsNone(worst["costs"]["gpu"])

    def test_missing_replay_evidence(self) -> None:
        path = self.old.parent / "a-1" / "summary.json"
        run = json.loads(path.read_bytes())
        run["settings"]["options"] = {"CXBX_INPUT_POLL_SEQUENCE": "1@16"}
        path.write_text(json.dumps(run))
        with self.assertRaisesRegex(ValueError, "incomplete controller replay"):
            self.compare()

    def test_incomplete_or_duplicate(self) -> None:
        data = json.loads(self.new.read_bytes())
        for items in (
            data["attempts"][:-1],
            data["attempts"] * 2,
            [{**data["attempts"][0], "status": "fail"}],
            [{**data["attempts"][0], "summary": "../summary.json"}],
        ):
            self.new.write_text(json.dumps({"schema_version": 1, "attempts": items}))
            with self.assertRaises(ValueError):
                self.compare()

    def test_timing_evidence(self) -> None:
        path = self.new.parent / "b-1" / "run.log"
        for text in (
            frame(0, 0) + frame(1, 5000),
            frame(0, 0) + frame(2, 2000000),
            frame(0, 0) + "VULKAN| profile v=2\n" + frame(1, 2000000),
        ):
            path.write_text(text)
            with self.assertRaises(ValueError):
                times.measure(path, 0, 1000000, 1)

    def test_replay_range_and_workload_drift(self) -> None:
        args = [str(self.old), str(self.new), "--frame-range", "2", "101", "--min-frames", "100"]
        with self.assertRaisesRegex(ValueError, "verified controller"):
            times.compare(self.old, self.new, 0, 1, 100, None, frame_range=(2, 101))
        for folder in (self.old.parent, self.new.parent):
            for path in folder.glob("*/summary.json"):
                run = json.loads(path.read_bytes())
                run["settings"].update(verify_pad=True, options={"CXBX_INPUT_POLL_SEQUENCE": "0@0"})
                run["log"].update(input_polls=[[0, 0]], recorded_pad=[[0] * 14])
                path.write_text(json.dumps(run))
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(times.main([*args, "--max-slowdown", "10"]), 1)
            self.assertEqual(times.main([*args, "--min-frames", "101"]), 2)
            with self.assertRaises(SystemExit):
                times.main([*args, "--start", "1"])
        for folder in (self.old.parent, self.new.parent):
            path = folder / "b-1" / "run.log"
            lines = path.read_text().splitlines(keepends=True)
            lines[80] = frame(80, 32000)
            path.write_text("".join(lines))
        path = self.new.parent / "a-2" / "run.log"
        path.write_text(
            path.read_text().replace(
                frame(101, 14000), frame(101, 31000).replace("draws=2", "draws=3")
            )
        )
        report = times.compare(self.old, self.new, 0, 1, 100, 10, frame_range=(2, 101))
        first = report["scenarios"][0]
        self.assertFalse(first["workload_matches"])
        self.assertIsNone(first["recurring_frames"])
        self.assertEqual(report["scenarios"][1]["recurring_frames"], [80])
        self.assertEqual(first["regressions"], [])
        new = first["attempts"][1]["candidate"]
        self.assertEqual(new["workload"]["matching_frames"], 99)
        self.assertEqual(
            new["workload"]["first_difference"], {"frame": 101, "changes": {"draws": [2, 3]}}
        )
        self.assertEqual(new["slowest_percent"]["frames"], 1)
        self.assertEqual(new["slowest_percent"]["costs"]["wall"], 31)
        self.assertEqual(new["slowest_percent"]["examples"][0]["line"], 102)
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(times.main(args), 0)
            self.assertEqual(times.main([*args, "--max-slowdown", "10"]), 2)

    def test_exit_codes(self) -> None:
        args = [str(self.old), str(self.new), "--start", "1", "--end", "2", "--min-frames", "40"]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(times.main(args), 0)
            self.assertEqual(times.main([*args, "--max-slowdown", "10"]), 1)
            self.assertEqual(times.main([*args, "--max-slowdown", "nan"]), 2)
            self.assertEqual(times.main([*args, "--min-frames", "300"]), 2)
