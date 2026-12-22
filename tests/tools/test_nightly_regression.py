# SPDX-License-Identifier: MIT
"""Verify the local regression session without guest executables or audio devices."""

import contextlib
import io
import json
import struct
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compatibility
import nightly_regression as nightly
import run_title
import visual_frames


class NightlyTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.exe = self.root / "candidate.exe"
        self.exe.touch()
        self.reference = self.root / "reference.exe"
        self.reference.touch()
        self.out = self.root / "results"
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))

    def test_missing_reference_runs_independent_checks_without_false_pass(self) -> None:
        def execute(
            rows: list[compatibility.Row],
            folder: Path,
            exe: Path,
            prior: Path | None,
            budget: None,
            *,
            dashboard: bool,
        ) -> int:
            self.assertIsNone(prior)
            self.assertEqual(exe, self.exe)
            self.assertTrue(dashboard)
            (folder / "batch.json").write_text('{"attempts":[{}]}')
            return 0

        with (
            patch.object(compatibility, "scenarios", return_value=[]),
            patch.object(compatibility, "execute", side_effect=execute) as calls,
        ):
            self.assertEqual(nightly.nightly(self.exe, self.out, None, None, None), 2)
            self.assertEqual(calls.call_count, 2)
            summary = (self.out / "summary.md").read_text()
            self.assertIn("[standalone]", summary)
            self.assertNotIn("[comparison]", summary)
            self.assertEqual(summary.count("inconclusive"), 2)
            with self.assertRaises(FileExistsError):
                nightly.nightly(self.exe, self.out, None, None, None)

    def test_regression_takes_precedence_over_unavailable_audio_and_games(self) -> None:
        def execute(
            rows: list[compatibility.Row],
            folder: Path,
            exe: Path,
            prior: Path | None,
            budget: None,
            *,
            dashboard: bool,
        ) -> int:
            if folder.name == "audio":
                raise ValueError("private diagnostic")
            (folder / "batch.json").write_text('{"attempts":[{}]}')
            if folder.name == "reference":
                self.assertEqual(exe, self.reference)
                return 0
            self.assertEqual(prior, self.out / "reference/batch.json")
            return 1

        with (
            patch.object(compatibility, "scenarios", return_value=[]),
            patch.object(compatibility, "execute", side_effect=execute),
        ):
            self.assertEqual(nightly.nightly(self.exe, self.out, self.reference, None, None), 1)
        summary = (self.out / "summary.md").read_text()
        self.assertIn("[comparison]", summary)
        self.assertNotIn("private diagnostic", summary)
        self.assertIn("private diagnostic", (self.out / "audio/nightly.log").read_text())

    def test_summary_separates_changed_games_and_retains_frame_zero(self) -> None:
        text = nightly.scenario_summary(
            {
                "target": {"change": "improved"},
                "second": {"change": "regressed", "first_frame": 0},
                "control": {"change": "unchanged"},
                "standalone": {"change": "uncompared"},
            }
        )
        self.assertIn("**Regressed** `second` (first difference at frame 0)", text)
        self.assertIn("**Improved** `target`", text)
        self.assertIn("**Unchanged** `control`", text)
        self.assertNotIn("standalone", text)

    def test_exploratory_timed_inputs_cannot_be_a_reviewed_plan(self) -> None:
        with self.assertRaisesRegex(ValueError, "incomplete replay"):
            nightly.game_plan(nightly.GAMES, self.root / "batch.json")

    def test_recheck_all_recordings_and_images_before_launch(self) -> None:
        games = tomllib.loads(nightly.GAMES.read_text(encoding="utf-8-sig"))["scenario"]
        plan = self.root / "plan.toml"
        baseline = self.root / "batch.json"
        (self.root / "pad.toml").write_text("poll_input=[[0,4]]")
        self.enterContext(
            patch.object(
                run_title,
                "read_xbe_info",
                side_effect=lambda path: {"title_id": int(path.stem, 16)},
            )
        )
        attempts = []
        for game in games:
            name, title = game["name"], game["title_id"]
            xbe = self.root / f"{title}.xbe"
            xbe.write_bytes(title.encode())
            with plan.open("a") as stream:
                stream.write(
                    f'[[scenario]]\nname="{name}"\nxbe="{xbe.name}"\ntitle_id="{title}"\n'
                    'repeat=3\ncontroller="pad.toml"\nreview_goal="scene"\nvisual_frames=[7]\n'
                    'checkpoints=["ready"]\nexpect="clean exit"\n'
                    "present={max_gap_seconds=2,max_slowdown_percent=20}\n"
                )
            for attempt in range(1, 4):
                folder = self.root / f"{name}-{attempt}"
                (folder / "frames").mkdir(parents=True)
                image = self.root / "cxbx_visual_7.bmp"
                header = bytearray(54)
                struct.pack_into("<2sI", header, 0, b"BM", 310)
                struct.pack_into("<IIiiHHI", header, 10, 54, 40, 8, -8, 1, 32, 0)
                image.write_bytes(header + bytes(range(256)))
                summary = {
                    "schema_version": 1,
                    "scenario": name,
                    "title_id": title,
                    "provenance": {
                        "xbe": run_title.digest(xbe),
                        "exe": "app",
                        "dll": "dll",
                        "host": "pc",
                    },
                    "settings": {
                        "verify_pad": True,
                        "options": {"CXBX_INPUT_POLL_SEQUENCE": "0@4"},
                        "present": {"max_gap_seconds": 2, "max_slowdown_percent": 20},
                        "visual_frames": [7],
                    },
                    "log": {
                        "batch_exit": 0,
                        "checkpoints": ["ready"],
                        "input_active": True,
                        "input_polls": [[0, 0]],
                        "recorded_pad": [[0, 4] + [0] * 12],
                        "presents": {"first": 0, "last": 4000, "gap": 20, "count": 201},
                    },
                    "visual_frames": visual_frames.collect(folder, self.root, [7], {"7": "upload"}),
                }
                (folder / "summary.json").write_text(json.dumps(summary))
                attempts.append(
                    {
                        "name": name,
                        "attempt": attempt,
                        "status": "pass",
                        "review_goal": "scene",
                        "summary": f"{folder.name}/summary.json",
                    }
                )
        baseline.write_text(json.dumps({"schema_version": 1, "attempts": attempts}))
        rows = nightly.game_plan(plan, baseline)
        self.assertEqual(sum(r["repeat"] for r in rows), 18)
        batch = baseline.read_text()
        for field, value, reason in (
            ("review_goal", "unreviewed scene", "review goal"),
            ("summary", str(Path(attempts[0]["summary"]).parent), "own summary"),
        ):
            changed = json.loads(batch)
            changed["attempts"][1][field] = value
            baseline.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, reason):
                nightly.game_plan(plan, baseline)
        baseline.write_text(batch)
        path = self.root / attempts[-1]["summary"]
        original = path.read_text()
        for field in ("host", "dll", "exe", "title_id"):
            altered = json.loads(original)
            target = altered if field == "title_id" else altered["provenance"]
            target[field] = "changed"
            path.write_text(json.dumps(altered))
            with self.assertRaisesRegex(ValueError, "baseline"):
                nightly.game_plan(plan, baseline)
        path.write_text(original)
        with patch.object(
            sys,
            "argv",
            ["nightly", "--check-games", "--games", str(plan), "--baseline", str(baseline)],
        ):
            self.assertEqual(nightly.main(), 0)
        (self.root / "pad.toml").write_text("poll_input=[[0,5]]")
        with self.assertRaisesRegex(ValueError, "incomplete baseline"):
            nightly.game_plan(plan, baseline)
        (self.root / "pad.toml").write_text("poll_input=[[0,4]]")
        (self.root / attempts[-1]["summary"]).parent.joinpath("frames/cxbx_visual_7.bmp").unlink()
        with self.assertRaisesRegex(ValueError, "#3: incomplete baseline"):
            nightly.game_plan(plan, baseline)
