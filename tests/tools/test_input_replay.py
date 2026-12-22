# SPDX-License-Identifier: MIT
"""Controller schedule conversion and evidence for performance comparisons."""

import json
import sys
import tempfile
import unittest
from collections.abc import Mapping
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compare_runs
import compatibility
import run_title


class InputReplayTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.xbe = self.root / "game.xbe"
        self.xbe.touch()
        self.plan = self.root / "plan.toml"
        self.plan.write_text(
            '[[scenario]]\nname="game"\nxbe="game.xbe"\nrepeat=3\nperformance=true\n'
            "input=[[0,0],[100,16,128],[450,0]]\n"
            'checkpoints=["timed input injection active","round"]\n'
        )
        self.states = [[0] * 14, [104, 16, 128] + [0] * 11, [121] + [0] * 13]
        self.batch = self.root / "batch.json"
        self.batch.write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "attempts": [
                        {"name": "game", "attempt": 1, "status": "pass", "summary": "summary.json"}
                    ],
                }
            )
        )
        self.summary = self.root / "summary.json"
        self.summary.write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "scenario": "game",
                    "provenance": {"xbe": run_title.digest(self.xbe)},
                    "stop_reason": "deadline",
                    "guest_found": True,
                    "settings": {
                        "record_pad": True,
                        "options": {"CXBX_INPUT_STATE_SEQUENCE": "0@0;100@16,128;450@0"},
                    },
                    "log": {"recorded_pad": self.states, "batch_exit": None},
                }
            )
        )

    def test_record_once_and_replay_all_attempts(self) -> None:
        (row,) = compatibility.scenarios(self.plan, record_input=True)
        self.assertEqual(row["repeat"], 1)
        self.assertIn("--record-pad", row["argv"])
        self.assertNotIn("CXBX_VK_PROFILE=1", row["argv"])
        (row,) = compatibility.scenarios(self.plan, replay_input=self.batch)
        self.assertEqual(row["repeat"], 3)
        self.assertEqual(row["checkpoints"], ["poll input injection active", "round"])
        self.assertEqual(row["polls"], [[0, 0], [1, 104], [2, 121]])
        self.assertIn("CXBX_VK_PROFILE=1", row["argv"])
        self.assertNotIn("--record-pad", row["argv"])

    def test_reject_wrong_recording(self) -> None:
        original = json.loads(self.summary.read_bytes())
        for fields in (
            {"scenario": "other"},
            {"provenance": {"xbe": "other"}},
            {"log": {"recorded_pad": self.states[:-1]}},
            {"log": {"recorded_pad": self.states, "pad_overflow": True}},
            {"stop_reason": "visible"},
        ):
            self.summary.write_text(json.dumps({**original, **fields}))
            with self.assertRaises(ValueError):
                compatibility.scenarios(self.plan, replay_input=self.batch)
        self.summary.write_text(json.dumps(original))
        self.plan.write_text(self.plan.read_text().replace("100,16", "90,16"))
        with self.assertRaises(ValueError):
            compatibility.scenarios(self.plan, replay_input=self.batch)

    def test_visual_replay_uses_the_same_swap_schedule(self) -> None:
        (timed,) = compatibility.scenarios(self.plan, swap_input=True)
        self.plan.write_text(
            self.plan.read_text().replace("performance=true", "visual_frames=[6,27]")
        )
        (visual,) = compatibility.scenarios(self.plan, swap_input=True)
        self.assertEqual(visual["visual_frames"], [6, 27])
        self.assertIn("CXBX_INPUT_SWAP_SEQUENCE=0@0;6@16,128;27@0", visual["argv"])
        self.assertEqual(visual["checkpoints"], timed["checkpoints"])
        self.assertNotIn("CXBX_VK_PROFILE=1", visual["argv"])
        with self.assertRaises(ValueError):
            compatibility.scenarios(self.plan, record_input=True)

    def test_swap_schedule_and_collisions(self) -> None:
        (row,) = compatibility.scenarios(self.plan, swap_input=True)
        self.assertIn("CXBX_INPUT_SWAP_SEQUENCE=0@0;6@16,128;27@0", row["argv"])
        self.assertEqual(row["checkpoints"], ["swap input injection active", "round"])
        with patch.dict("os.environ", {"CXBX_INPUT_SWAP_SEQUENCE": "0@0"}):
            with self.assertRaises(ValueError):
                compatibility.scenarios(self.plan)
        self.plan.write_text(self.plan.read_text().replace("450,0", "101,0"))
        with self.assertRaises(ValueError):
            compatibility.scenarios(self.plan, swap_input=True)

    def test_swap_replay_reports_the_unpolled_interval(self) -> None:
        log = self.root / "run.log"
        log.write_text(
            "EmuXapi: swap input origin=23\n"
            "EmuXapi: swap input frame=0 swap=0 poll=0 buttons=0x0000 previous=0\n"
            "EmuXapi: swap input frame=1 swap=9 poll=10 buttons=0x0010 previous=4\n"
        )
        summary = run_title.summarize_log(log)
        self.assertEqual(summary["swap_origin"], 23)
        self.assertEqual(summary["swap_previous"], [0, 4])
        run = {
            "settings": {
                "verify_pad": True,
                "options": {"CXBX_INPUT_SWAP_SEQUENCE": "0@0;6@16;27@0"},
            },
            "log": summary,
        }
        issue = compare_runs.replay_issue(run) or ""
        self.assertIn("observed state 1 at swap 9 on poll 10", issue)
        self.assertIn("no reads at swaps 5 through 8", issue)
        summary["input_swaps"][1][1] = 6
        self.assertIn(
            "expected controller state 2 at swap 27", compare_runs.replay_issue(run) or ""
        )
        other = {**run, "log": {**summary, "swap_origin": 24}}
        self.assertIn(
            "different first controller read presentation",
            compare_runs.input_mismatches(run, other),
        )
        summary["input_swaps"][1] = [2, 28, 10]
        self.assertIn("observed state 2 at swap 28", compare_runs.replay_issue(run) or "")
        log.write_text(log.read_text() + "EmuXapi: swap input origin=24\n")
        self.assertEqual(
            compare_runs.replay_issue({**run, "log": run_title.summarize_log(log)}),
            "invalid swap origin",
        )

    def test_swap_evidence_checks_values_and_positions(self) -> None:
        log = self.root / "run.log"
        lines = ["EmuXapi: swap input injection active (3 frames)"]
        for index, (swap, frame) in enumerate(zip([0, 6, 27], self.states, strict=True)):
            lines.append(
                f"EmuXapi: swap input frame={index} swap={swap} poll={frame[0]} buttons=0x0000"
            )
            lines.append(
                f"EmuXapi: recorded poll={frame[0]} state=" + ",".join(map(str, frame[1:]))
            )
        log.write_text("\n".join(lines))
        summary = run_title.summarize_log(log)
        self.assertTrue(summary["input_active"])
        settings = {
            "verify_pad": True,
            "options": {"CXBX_INPUT_SWAP_SEQUENCE": "0@0;6@16,128;27@0"},
        }
        self.assertIsNone(compare_runs.replay_issue({"settings": settings, "log": summary}))
        fields: Mapping[str, object]
        for fields in (
            {"input_swaps": [[0, 0, 0], [1, 7, 104], [2, 27, 121]]},
            {"input_swaps": [[0, 0, 0], [1, 6, 104], [2, 27, 104]]},
            {"input_swaps": []},
            {"pad_overflow": True},
            {"recorded_pad": [self.states[0], [104, 16, 127] + [0] * 11, self.states[2]]},
        ):
            self.assertTrue(
                compare_runs.replay_issue({"settings": settings, "log": {**summary, **fields}})
            )
