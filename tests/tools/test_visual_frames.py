# SPDX-License-Identifier: MIT
"""Check visual regressions and replay plans without a GPU or a game library."""

import json
import shutil
import struct
import sys
import tempfile
import tomllib
import unittest
import zlib
from pathlib import Path
from typing import Any
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import check_scenes
import compare_runs
import compat_dashboard
import compatibility
import run_title
import visual_frames

TOOLS = Path(__file__).resolve().parents[2] / "tools"


class VisualTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.capture = self.root / "cxbx_visual_7.bmp"
        self.plan = self.root / "plan.toml"
        self.xbe = self.root / "default.xbe"
        self.xbe.touch()

    def test_dim_frame_limits_use_visible_channels_and_reject_missing_thresholds(self) -> None:
        plan = (
            '[[scenario]]\nname="scene"\nxbe="default.xbe"\n'
            'expect="clean exit"\nvisual_frames=[7]\n'
        )
        self.plan.write_text(plan + "visual_min_mean_rgb=[1]\n")
        row = compatibility.scenarios(self.plan)[0]
        self.assertEqual(visual_frames.dim_frames(row, self.run_data(191)), [7])
        self.assertEqual(visual_frames.dim_frames(row, self.run_data(192, alpha=0)), [])
        for bad in ("[]", "[0]", "[256]", "[true]", "[1,2]"):
            self.plan.write_text(plan + f"visual_min_mean_rgb={bad}\n")
            with self.assertRaisesRegex(ValueError, "visual_min_mean_rgb"):
                compatibility.scenarios(self.plan)

    def run_data(
        self, color: int = 1, alpha: int = 255, *, tolerance: list[int] | None = None
    ) -> dict[str, Any]:
        pixels = bytearray(8 * 8 * 4)
        pixels[4 * (8 * 3 + 6)] = color
        pixels[3::4] = bytes([alpha]) * 64
        header = bytearray(54)
        struct.pack_into("<2sI", header, 0, b"BM", 54 + len(pixels))
        struct.pack_into("<IIiiHHI", header, 10, 54, 40, 8, -8, 1, 32, 0)
        self.capture.write_bytes(header + pixels)
        out = self.root / f"run-{color}-{alpha}"
        (out / "frames").mkdir(parents=True, exist_ok=True)
        summary: dict[str, Any] = {
            "schema_version": 1,
            "log": {"batch_exit": 0, "checkpoints": []},
            "settings": {"visual_frames": [7]},
            "provenance": {"xbe": "test", "exe": "launcher", "dll": "runtime"},
            "visual_frames": visual_frames.collect(out, self.root, [7], {"7": "upload"}),
        }
        if tolerance is not None:
            summary["settings"]["visual_tolerance"] = tolerance
        (out / "summary.json").write_text(json.dumps(summary))
        return compare_runs.load(out)

    def test_ordered_window_keeps_strict_default_and_other_settings(self) -> None:
        a, b = self.run_data(), self.run_data()

        def select(run: dict[str, Any], frames: list[int]) -> None:
            run["settings"]["visual_frames"] = frames
            run["visual_frames"] = [dict(run["visual_frames"][0], frame=f) for f in frames]

        select(a, [7, 8])
        select(b, [6, 7, 11])
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "inconclusive")
        report = compare_runs.compare(a, b, visual_window=1)
        self.assertEqual(report["verdict"], "match")
        self.assertEqual([m["candidate"] for m in report["visual_matches"]], [6, 7])
        select(b, [7, 11])
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["first_frame"], 8)
        select(b, [6, 7, 8])
        self.assertEqual(
            [m["offset"] for m in compare_runs.compare(a, b, visual_window=1)["visual_matches"]],
            [0, 0],
        )
        b["settings"]["seconds"] = 1
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["verdict"], "inconclusive")
        b["settings"].pop("seconds")
        b["visual_frames"][0]["error"] = "missing"
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["verdict"], "inconclusive")

    def test_window_preserves_pixel_tolerance_and_source(self) -> None:
        a, b = self.run_data(tolerance=[1, 0]), self.run_data(2, tolerance=[1, 0])
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["verdict"], "match")
        b["visual_frames"][0]["source"] = "target"
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["verdict"], "different")
        with self.assertRaises(ValueError):
            compare_runs.compare(a, b, visual_window=-1)

    def test_verified_candidate_samples_match_in_order_only(self) -> None:
        def sequence(name: str, colors: dict[int, int]) -> dict[str, Any]:
            run = self.run_data()
            out = self.root / name
            (out / "frames").mkdir(parents=True)
            for frame, color in colors.items():
                self.run_data(color)
                (self.root / f"cxbx_visual_{frame}.bmp").write_bytes(self.capture.read_bytes())
            run["settings"]["visual_frames"] = list(colors)
            run["visual_frames"] = visual_frames.collect(
                out, self.root, list(colors), {str(frame): "upload" for frame in colors}
            )
            (out / "summary.json").write_text(json.dumps(run))
            return compare_runs.load(out)

        a = sequence("before", {10: 5, 12: 6})
        b = sequence("after", {9: 2, 10: 3, 11: 5, 12: 4, 13: 6})
        self.assertEqual(compare_runs.compare(a, b, visual_window=1)["verdict"], "match")
        reversed_frames = sequence("reverse", {10: 6, 12: 5})
        self.assertEqual(
            compare_runs.compare(a, reversed_frames, visual_window=2)["verdict"], "different"
        )

    def test_pixel_diff_ignores_alpha_and_locates_first_changed_tile(self) -> None:
        before = self.run_data()
        self.assertEqual(compare_runs.compare(before, self.run_data(alpha=0))["verdict"], "match")
        result = compare_runs.compare(before, self.run_data(2))
        self.assertEqual(result["verdict"], "different")
        self.assertEqual(result["first_frame"], 7)
        self.assertEqual(result["changes"]["visual"]["changed_tiles_xy"], [[6, 3]])
        self.assertEqual(result["changes"]["visual"]["bounds_xyxy"], [6, 3, 7, 4])
        self.assertEqual(result["changes"]["visual"]["outlier_pixels"], 1)

    def test_scene_rgb_tolerance_order_and_missing_evidence(self) -> None:
        reference = self.root / "reference.toml"
        data = (
            'title_id="12345678"\nsource="reviewed"\nsize=[8,8]\n'
            '[[scene]]\nname="start"\nframes=[7,8]\nsamples=[[6,3,0x000010]]\ndelta=1\n'
        )
        reference.write_text(data)
        spec = check_scenes.load(reference)
        run = self.run_data(15)
        self.assertEqual(
            check_scenes.sample(run, 7, [[6, 3], [0, 0]]),
            "samples = [[6, 3, 0x00000F], [0, 0, 0x000000]]",
        )
        with self.assertRaises(ValueError):
            check_scenes.sample(run, 7, [[8, 3]])
        with self.assertRaisesRegex(ValueError, "title ID"):
            check_scenes.check(spec, run)
        run["title_id"] = "12345678"
        self.assertEqual(check_scenes.check(spec, run)["status"], "match")
        spec["scene"][0]["delta"] = 0
        self.assertEqual(check_scenes.check(spec, run)["status"], "different")
        reference.write_text(data + '[[scene]]\nname="later"\nframes=[7,8]\nsamples=[[6,3,15]]\n')
        spec = check_scenes.load(reference)
        missing = check_scenes.check(spec, run)
        self.assertEqual(missing["first_missing"], "later")
        self.assertEqual(missing["status"], "inconclusive")
        run["visual_frames"][0]["error"] = "invalid BMP"
        self.assertEqual(check_scenes.check(spec, run)["first_missing"], "start")
        for invalid in ("[8,3,1]", "[6,3,true]", "[6,3,-1]", "[6,3,0x1000000]"):
            reference.write_text(data.replace("[6,3,0x000010]", invalid))
            with self.assertRaises(ValueError):
                check_scenes.load(reference)

    def test_visual_checkpoint_gates_scenario(self) -> None:
        reference = self.root / "reference.toml"
        reference.write_text(
            'title_id="12345678"\nsource="local"\nsize=[8,8]\n'
            '[[scene]]\nname="level"\nframes=[7,7]\nsamples=[[6,3,5]]\n'
        )
        self.plan.write_text(
            '[[scenario]]\nname="scene"\nxbe="default.xbe"\ntitle_id="12345678"\n'
            'expect="clean exit"\nvisual_frames=[7]\nscene_checks="reference.toml"\n'
        )
        with patch.object(run_title, "read_xbe_info", return_value={"title_id": 0x12345678}):
            row = compatibility.scenarios(self.plan)[0]
            for value, expected in [(5, "pass"), (4, "fail")]:
                run = self.run_data(value)
                run["title_id"] = "12345678"
                self.assertEqual(compatibility.assess(row, run), expected)
            self.plan.write_text(self.plan.read_text().replace("frames=[7]", "frames=[8]"))
            with self.assertRaisesRegex(ValueError, "ordered visual"):
                compatibility.scenarios(self.plan)

    def test_solid_reference_is_weak_and_new_black_screen_is_a_change(self) -> None:
        blank, normal = self.run_data(0), self.run_data()
        self.assertEqual(compare_runs.compare(blank, blank)["verdict"], "inconclusive")
        self.assertEqual(compare_runs.compare(normal, blank)["verdict"], "different")

    def test_tolerance_is_explicit_and_never_waives_a_blank_candidate(self) -> None:
        before = self.run_data(tolerance=[2, 0])
        near = self.run_data(3, tolerance=[2, 0])
        self.assertEqual(compare_runs.compare(before, near)["verdict"], "match")
        far = self.run_data(4, tolerance=[2, 0])
        result = compare_runs.compare(before, far)
        self.assertEqual(result["verdict"], "different")
        self.assertEqual(result["changes"]["visual"]["outlier_pixels"], 1)
        self.assertEqual(result["changes"]["visual"]["max_channel_delta"], 3)
        one = self.run_data(4, tolerance=[2, 1])
        self.assertEqual(compare_runs.compare(before, one)["verdict"], "inconclusive")
        self.assertEqual(compare_runs.compare(before, self.run_data(4))["verdict"], "inconclusive")
        left = self.run_data(tolerance=[2, 1])
        self.assertEqual(compare_runs.compare(left, one)["verdict"], "match")
        blank = self.run_data(0, tolerance=[2, 1])
        self.assertEqual(compare_runs.compare(left, blank)["verdict"], "different")
        self.assertTrue(visual_frames.issues(self.run_data(tolerance=[2, 64])))
        for bad in ([1], [-1, 0], [255, 0], [True, 1], [1, -1]):
            with self.assertRaises(ValueError):
                visual_frames.validate_tolerance(bad)

    def test_identical_frames_do_not_mask_an_unfinished_replay(self) -> None:
        run = self.run_data()
        run["settings"]["options"] = {"CXBX_INPUT_POLL_SEQUENCE": "0@4,255;2@0"}
        run["log"]["input_polls"] = [[0, 0]]
        self.assertIn("incomplete controller replay", compare_runs.compare(run, run)["reasons"])
        run["log"]["input_polls"].append([1, 2])
        self.assertEqual(compare_runs.compare(run, run)["verdict"], "match")
        run["settings"]["verify_pad"] = True
        run["log"]["recorded_pad"] = [[0, 4, 255] + [0] * 11, [2] + [0] * 13]
        self.assertEqual(compare_runs.compare(run, run)["verdict"], "match")
        run["log"]["recorded_pad"][0][2] = 0
        self.assertEqual(compare_runs.compare(run, run)["verdict"], "inconclusive")

    def test_deleted_or_replaced_files_cannot_match_a_saved_hash(self) -> None:
        before = self.run_data()
        folder = self.root / "run-1-255"
        path = folder / "frames" / self.capture.name
        self.run_data(2)
        path.write_bytes(self.capture.read_bytes())
        for _ in range(2):
            report = compare_runs.compare(before, compare_runs.load(folder))
            self.assertEqual(report["verdict"], "inconclusive")
            path.unlink(missing_ok=True)

    def test_dashboard_marks_only_pixels_above_tolerance_and_shows_earliest_frame(self) -> None:
        before, after = self.run_data(1, tolerance=[2, 0]), self.run_data(4, tolerance=[2, 0])
        before["log"]["nv2a_draws_per_frame"] = {"0": 1}
        after["log"]["nv2a_draws_per_frame"] = {"0": 2}
        result = compare_runs.compare(before, after)
        self.assertEqual(result["first_frame"], 0)
        self.assertEqual(result["changes"]["visual"]["frame"], 7)
        trial = self.root / "trial"
        trial.mkdir()
        compat_dashboard.compare_images(trial, before, after, 7)
        page = (trial / "compare.html").read_text()
        for name in ("baseline", "candidate", "difference"):
            self.assertIn(f'src="{name}.png"', page)
            self.assertTrue((trial / f"{name}.png").is_file())
        png = (trial / "difference.png").read_bytes()
        pixels = zlib.decompress(png[png.index(b"IDAT") + 4 :])
        offset = 3 * (8 * 3 + 1) + 1 + 6 * 3
        self.assertEqual(pixels, bytes(offset) + b"\xff\x91\0" + bytes(200 - offset - 3))
        attempts = [
            {
                "name": "demo",
                "attempt": 1,
                "directory": "trial",
                "status": "different",
                "comparison": result,
                "image_comparison": "compare.html",
            }
        ]
        groups = compatibility.aggregate(attempts)
        self.assertEqual(groups["demo"]["first_frame"], 0)
        compat_dashboard.write(self.root, {"attempts": attempts, "scenarios": groups})
        dashboard = (self.root / "dashboard.html").read_text()
        self.assertIn("trial/compare.html", dashboard)
        self.assertIn("first observed difference at frame 0", dashboard)

    def test_missing_or_malformed_captures(self) -> None:
        run = self.run_data()
        self.capture.write_bytes(self.capture.read_bytes()[:-1])
        with self.assertRaises(ValueError):
            visual_frames.fingerprint(self.capture)
        for sources in ({}, {"7": "target"}):
            run["visual_frames"] = visual_frames.collect(self.root, self.root, [7], sources)
            self.assertTrue(visual_frames.issues(run))
        run["visual_frames"] = []
        self.assertTrue(visual_frames.issues(run))
        for invalid in ([], [True], [-1], [1, 1], [2, 1], [2**32], list(range(65))):
            with self.assertRaises(ValueError):
                visual_frames.validate(invalid)

    def test_truckers_startup_is_independent_of_reviewed_nightly_games(self) -> None:
        self.plan.write_bytes((TOOLS / "truckers_startup.example.toml").read_bytes())
        image = self.root / "games/big-mutha-truckers/default.xbe"
        image.parent.mkdir(parents=True)
        image.touch()
        with patch.object(run_title, "read_xbe_info", return_value={"title_id": 0x454D0002}):
            (row,) = compatibility.scenarios(self.plan)
        self.assertEqual(row["repeat"], 3)
        self.assertEqual(row["argv"].count("--visual-frame"), 3)
        self.assertIn("--record-pad", row["argv"])
        self.assertIn("timed input frame=17 ", row["checkpoints"])

    def test_game_plan_uses_six_distinct_images_and_repeats(self) -> None:
        self.plan.write_bytes((TOOLS / "game_regression.example.toml").read_bytes())
        entries = tomllib.loads(self.plan.read_text())["scenario"]
        ids = {}
        for entry in entries:
            path = self.root / entry["xbe"]
            path.parent.mkdir(parents=True)
            path.touch()
            ids[path] = int(entry["title_id"], 16)
        self.assertEqual(len(set(ids.values())), 6)
        with patch.object(run_title, "read_xbe_info", side_effect=lambda p: {"title_id": ids[p]}):
            rows = compatibility.scenarios(self.plan)
            self.assertEqual(len(rows), 6)
            for row in rows:
                self.assertEqual(row["repeat"], 3)
                self.assertIn("max_gap_seconds", row["present"])
                self.assertIn("max_slowdown_percent", row["present"])
                self.assertTrue(row["review_goal"])
                self.assertTrue(row["input"] and row["checkpoints"])
                self.assertEqual(row["argv"].count("--visual-frame"), 3)
                if row["name"] in {
                    "samurai-shodown-v",
                    "soul-calibur-2",
                    "arx-fatalis",
                    "nfs-underground",
                }:
                    self.assertEqual(row["argv"][row["argv"].index("--shots") + 1], "6")
                self.assertIn("--record-pad", row["argv"])
            ids[path] = 0
            with self.assertRaisesRegex(ValueError, "title ID"):
                compatibility.scenarios(self.plan)

    def test_unstable_repeats_cannot_be_used_as_a_baseline(self) -> None:
        self.plan.write_text(
            '[[scenario]]\nname="scene"\nxbe="default.xbe"\nrepeat=2\n'
            'checkpoints=["ready"]\nexpect="clean exit"\nvisual_frames=[7]\n'
        )
        rows = compatibility.scenarios(self.plan)
        colors = iter((1, 2))

        def launch(argv: list[str]) -> int:
            color = next(colors)
            summary = self.run_data(color)
            summary["log"]["checkpoints"] = ["ready"]
            out = Path(argv[argv.index("--out") + 1]) / "run"
            shutil.copytree(self.root / f"run-{color}-255", out)
            (out / "summary.json").write_text(json.dumps(summary))
            return 0

        with patch.object(run_title, "main", side_effect=launch), patch("builtins.print"):
            self.assertEqual(compatibility.execute(rows, self.root, self.xbe, None, None), 2)
        batch = self.root / "batch.json"
        last = json.loads(batch.read_bytes())["attempts"][1]
        self.assertEqual(last["status"], "inconclusive")
        self.assertEqual(last["visual_issues"], ["unstable reference at frame 7"])
        with self.assertRaisesRegex(ValueError, "expected baseline status pass"):
            compatibility.baseline_paths(rows, batch, None)

    def test_recorded_transitions_replay_and_reject_conflicts(self) -> None:
        log = self.root / "run.log"
        log.write_text(
            "EmuXapi: recorded poll=0 state=4,255,0,0,0,0,0,0,0,-12,0,0,0\n"
            "EmuXapi: recorded poll=2 state=0,0,0,0,0,0,0,0,0,0,0,0,0\n"
        )
        states = run_title.summarize_log(log)["recorded_pad"]
        pad = self.root / "controller.toml"
        pad.write_text(f"poll_input = {json.dumps(states)}")
        plan = (
            '[[scenario]]\nname="play"\nxbe="default.xbe"\n'
            'controller="controller.toml"\nvisual_frames=[7]\n'
        )
        self.plan.write_text(plan)
        row = compatibility.scenarios(self.plan)[0]
        self.assertEqual(row["polls"], [[0, 0], [1, 2]])
        self.assertIn(
            "CXBX_INPUT_POLL_SEQUENCE=0@4,255,0,0,0,0,0,0,0,-12,0,0,0;2@0,0,0,0,0,0,0,0,0,0,0,0,0",
            row["argv"],
        )
        for extra in ("input=[[0,0]]", "poll_input=[[0,0]]", "performance=true"):
            self.plan.write_text(plan + extra)
            with self.assertRaises(ValueError):
                compatibility.scenarios(self.plan)
        for invalid in ("recorded poll=5 state=--", "recording overflow"):
            log.write_text(f"EmuXapi: {invalid}\n")
            self.assertTrue(run_title.summarize_log(log)["pad_overflow"])
