# SPDX-License-Identifier: MIT
"""Exercise a failing title and a known-good control through the batch CLI."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import check_emulation_fix
import compare_runs
import compat_dashboard
import compatibility
import run_title


class CrossTitleTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.exe = self.root / "launcher.exe"
        self.exe.touch()
        self.plan = self.root / "plan.toml"
        for name in ("target", "control"):
            (self.root / f"{name}.xbe").touch()
        self.plan.write_text(
            "".join(
                f'[[scenario]]\nname="{name}"\nxbe="{name}.xbe"\nrepeat=2\n'
                'expect="clean exit"\ncheckpoints=["ready","playable"]\n'
                for name in ("target", "control")
            )
        )
        self.broken = {"target"}
        self.changed_frame = False
        self.changed_image = False
        self.launches: list[str] = []
        self.enterContext(patch.object(run_title, "main", side_effect=self.launch))
        self.enterContext(patch("builtins.print"))
        code, self.baseline = self.batch("before")
        self.assertEqual(code, 1)
        self.broken.clear()
        self.launches.clear()

    def launch(self, argv: list[str]) -> int:
        name = argv[argv.index("--scenario") + 1]
        self.launches.append(name)
        directory = Path(argv[argv.index("--out") + 1]) / "run"
        directory.mkdir()
        log = directory / "run.log"
        crc = (
            "B"
            if self.changed_frame and name == "control" and self.launches.count(name) == 2
            else "A"
        )
        log.write_text(
            f"ready\nNVCRC| frame=7 addr=0x1 w=64 h=64 crc=0x{crc}\n"
            + ("" if name in self.broken else "playable\n")
            + "batch process exited with code 0."
        )
        image = "other" if self.changed_image and name == "target" else name
        summary = {
            "schema_version": 1,
            "scenario": name,
            "settings": {"checkpoints": ["ready", "playable"]},
            "log": run_title.summarize_log(log, ("ready", "playable")),
            "provenance": {"xbe": image, "exe": "launcher", "dll": "runtime"},
        }
        (directory / "summary.json").write_text(json.dumps(summary))
        return 0

    def batch(self, label: str, *args: str) -> tuple[int, Path]:
        out = self.root / label
        argv = ["compatibility", str(self.plan), "--out", str(out), "--exe", str(self.exe), *args]
        with patch.object(sys, "argv", argv):
            code = compatibility.main()
        return code, next(out.glob("*/batch.json"), out / "missing")

    def candidate(self) -> tuple[int, Path]:
        return self.batch("after", "--baseline", str(self.baseline), "--fix-target", "target")

    def test_list_needs_only_plan_and_counts_selected_deadlines(self) -> None:
        self.exe.unlink()
        (self.root / "control.xbe").unlink()
        with patch("builtins.print") as output:
            self.assertEqual(self.batch("list", "--list", "--only", "control")[0], 0)
            output.assert_any_call("control  2 x 30s")
            output.assert_called_with("Attempts = 2, scheduled = 60s, scenarios omitted = 1")
        self.assertEqual(self.launches, [])

    def test_only_uses_full_baseline_and_marks_partial_coverage(self) -> None:
        (self.root / "target.xbe").unlink()
        code, batch = self.batch(
            "focused", "--baseline", str(self.baseline), "--only", "control", "--dashboard"
        )
        self.assertEqual(code, 0)
        self.assertEqual(self.launches, ["control", "control"])
        report = json.loads(batch.read_bytes())
        self.assertEqual(report["omitted_scenarios"], ["target"])
        self.assertEqual(report["scenarios"]["control"]["change"], "unchanged")
        self.assertIn(
            "Omitted target", batch.with_name("dashboard.html").read_text(encoding="utf-8")
        )
        self.launches.clear()
        (self.root / "target.xbe").touch()
        self.assertEqual(self.batch("full", "--baseline", str(batch))[0], 2)
        self.assertEqual(self.launches, [])

    def test_focus_preserves_plan_order_and_requires_fix_control(self) -> None:
        self.plan.write_text(
            self.plan.read_text() + '[[scenario]]\nname="other"\nxbe="other.xbe"\n'
        )
        args = ("--baseline", str(self.baseline), "--fix-target", "target", "--only", "target")
        self.assertEqual(self.batch("alone", *args)[0], 2)
        self.assertEqual(self.launches, [])
        self.assertEqual(self.batch("pair", "--only", "control", *args)[0], 0)
        self.assertEqual(self.launches, ["target", "target", "control", "control"])

    def test_only_rejects_bad_names_and_incomplete_evidence_before_launch(self) -> None:
        args = ("--only", "control")
        self.assertEqual(self.batch("typo", *args, "--only", "missing")[0], 2)
        baseline = json.loads(self.baseline.read_bytes())
        attempts = baseline["attempts"]
        other = dict(attempts[-1], name="other")
        for invalid in (attempts[:-1], [*attempts, attempts[-1]], [*attempts, other]):
            baseline["attempts"] = invalid
            self.baseline.write_text(json.dumps(baseline))
            self.assertEqual(self.batch("bad", *args, "--baseline", str(self.baseline))[0], 2)
        self.plan.write_text(self.plan.read_text() + '[[scenario]]\nname="target"\n')
        self.assertEqual(self.batch("duplicate", *args)[0], 2)
        self.assertEqual(self.launches, [])

    def test_overlap_check_requires_process_audio(self) -> None:
        plan = (
            '[[scenario]]\nname="target"\nxbe="target.xbe"\nexpect="deadline"\n'
            "audio = { min_present_seconds = 10 }\n"
        )
        self.plan.write_text(plan)
        with self.assertRaisesRegex(ValueError, "requires process audio"):
            compatibility.scenarios(self.plan)
        self.plan.write_text(plan + 'audio_source = "process"\n')
        args = compatibility.scenarios(self.plan)[0]["argv"]
        self.assertEqual(args[args.index("--audio-source") + 1], "process")
        self.assertEqual(args[args.index("--audio-min-present-seconds") + 1], "10")

    def test_dashboard_records_missing_checkpoint_and_links(self) -> None:
        self.broken.add("target")
        code, batch = self.batch("report", "--dashboard")
        self.assertEqual(code, 1)
        report = batch.with_name("dashboard.html").read_text(encoding="utf-8")
        self.assertIn("Missing · playable", report)
        self.assertIn("attempt-0001/run/diagnosis.json", report)
        details = json.loads((batch.parent / "attempt-0001/run/diagnosis.json").read_bytes())
        self.assertEqual(details["progress"]["milestones"], [{"line": 1, "marker": "ready"}])
        self.assertEqual(details["progress"]["first_missing"], "playable")

    def test_timestamped_dashboard_shots_stay_inside_run(self) -> None:
        folder = self.root / "trial/run"
        folder.mkdir(parents=True)
        (folder / "fight 1.png").touch()
        (folder / "fight 2.png").touch()
        (folder.parent / "outside.png").touch()
        run = {
            "scenario": "<fight>",
            "shots": [
                {"path": "fight 1.png", "at_seconds": 9.5, "saved": True},
                {"saved": False},
                {"path": "../outside.png", "at_seconds": 30, "saved": True},
                {"path": "fight 2.png", "at_seconds": 65.125, "saved": True},
            ],
        }
        compat_dashboard.write_shots(folder, run)
        page = (folder / "shots.html").read_text(encoding="utf-8")
        self.assertIn("&lt;fight&gt;", page)
        self.assertIn("2 of 4 samples", page)
        self.assertIn("fight%201.png", page)
        self.assertLess(page.index("0:09.500"), page.index("1:05.125"))
        self.assertNotIn("outside", page)

    def test_poll_replay_requires_observed_transitions(self) -> None:
        self.plan.write_text(self.plan.read_text() + "poll_input=[[0,4,255],[2,0]]\n")
        row = compatibility.scenarios(self.plan)[1]
        self.assertIn("CXBX_INPUT_POLL_SEQUENCE=0@4,255;2@0", row["argv"])
        log = self.root / "run.log"
        prefix = (
            "ready\nEmuXapi: poll input injection active\n"
            "EmuXapi: poll input frame=0 poll=0 buttons=0x0004\n"
        )
        for poll, verdict in [(None, "inconclusive"), (3, "inconclusive"), (2, "pass")]:
            with self.subTest(poll=poll):
                last = "" if poll is None else f"EmuXapi: poll input frame=1 poll={poll}\n"
                log.write_text(prefix + last + "playable\nbatch process exited with code 0.\n")
                run = {"log": run_title.summarize_log(log, tuple(row["checkpoints"]))}
                self.assertEqual(compatibility.assess(row, run), verdict)
        with self.assertRaises(ValueError):
            compatibility.sequence([[1, 0]], 5, by_poll=True)
        self.plan.write_text(self.plan.read_text() + "input=[[0,0]]\n")
        with self.assertRaises(ValueError):
            compatibility.scenarios(self.plan)

    def test_only_the_named_failure_can_improve(self) -> None:
        self.assertEqual(self.batch("strict", "--baseline", str(self.baseline))[0], 2)
        code, path = self.candidate()
        self.assertEqual(code, 0)
        attempts = json.loads(path.read_bytes())["attempts"]
        self.assertEqual(
            [a["comparison"]["verdict"] for a in attempts], ["fixed", "fixed", "match", "match"]
        )

    def test_control_regression_even_on_one_repeat_fails_batch(self) -> None:
        self.changed_frame = True
        code, path = self.candidate()
        self.assertEqual(code, 1)
        report = json.loads(path.read_bytes())
        self.assertTrue(report["scenarios"]["control"]["mixed"])
        self.assertEqual(report["attempts"][-1]["comparison"]["first_frame"], 7)

    def test_report_lists_recovery_and_regression_without_changing_strict_gate(self) -> None:
        self.broken.add("control")
        code, batch = self.batch("comparison", "--report-against", str(self.baseline))
        self.assertEqual(code, 1)
        report = json.loads(batch.read_bytes())
        self.assertEqual(report["scenarios"]["target"]["change"], "improved")
        self.assertEqual(report["scenarios"]["control"]["change"], "regressed")
        html = batch.with_name("dashboard.html").read_text(encoding="utf-8")
        self.assertIn("Changes by scenario", html)
        self.assertIn("regressed", html)
        self.assertIn("improved", html)
        self.assertEqual(self.batch("strict-again", "--baseline", str(self.baseline))[0], 2)

    def test_crash_before_recording_completes_still_regresses(self) -> None:
        def interrupted(argv: list[str]) -> int:
            result = self.launch(argv)
            if self.launches[-1] != "control":
                return result
            path = Path(argv[argv.index("--out") + 1]) / "run/summary.json"
            run = json.loads(path.read_bytes())
            run["log"]["batch_exit"] = 0xC0000005
            run["recording_error"] = "missing controller recording"
            path.write_text(json.dumps(run))
            return 2

        with patch.object(run_title, "main", side_effect=interrupted):
            code, batch = self.batch("crash", "--report-against", str(self.baseline))
        self.assertEqual(code, 1)
        report = json.loads(batch.read_bytes())
        self.assertEqual(report["scenarios"]["control"]["change"], "regressed")
        for attempt in report["attempts"][-2:]:
            self.assertEqual(attempt["status"], "fail")
            self.assertEqual(attempt["comparison"]["confirmed_failure"], "guest error 0xC0000005")
            self.assertEqual(attempt["replay_issue"], "missing controller recording")

    def test_mixed_baseline_is_rejected_before_launch(self) -> None:
        baseline = json.loads(self.baseline.read_bytes())
        baseline["attempts"][0]["status"] = "pass"
        self.baseline.write_text(json.dumps(baseline))
        code, _ = self.batch("mixed", "--report-against", str(self.baseline))
        self.assertEqual(code, 2)
        self.assertFalse(self.launches)

    def test_target_must_reach_checkpoint_and_controls_still_run(self) -> None:
        self.broken.add("target")
        self.assertEqual(self.candidate()[0], 1)
        self.assertEqual(self.launches, ["target", "target", "control", "control"])

    def test_other_image_cannot_claim_a_fix(self) -> None:
        self.changed_image = True
        self.assertEqual(self.candidate()[0], 2)

    def test_one_session_requires_passing_test_and_distinct_game(self) -> None:
        build = self.root / "build"
        output = build / "src/cxbx"
        output.mkdir(parents=True)
        (output / "cxbx.exe").touch()
        (output / "Cxbx.dll").write_bytes(b"candidate")
        self.exe.with_name("Cxbx.dll").write_bytes(b"before")
        argv = [
            "check_emulation_fix",
            str(self.plan),
            "--before",
            str(self.exe),
            "--build-dir",
            str(build),
            "--target",
            "target",
            "--control",
            "control",
            "--test",
            "host-example",
            "--out",
            str(self.root / "session"),
        ]
        with (
            patch.object(sys, "argv", argv),
            patch.object(run_title, "read_xbe_info") as info,
            patch.object(check_emulation_fix, "build_and_test") as host,
        ):
            info.return_value = {"title_id": 1}
            self.assertEqual(check_emulation_fix.main(), 2)
            host.assert_not_called()
            info.side_effect = lambda path: {"title_id": 1 if path.stem == "target" else 2}
            host.return_value = 1
            self.assertEqual(check_emulation_fix.main(), 1)
            self.assertEqual(self.launches, [])
            host.return_value = 0
            launch = self.launch

            def reproduce(argv: list[str]) -> int:
                self.broken = {"target"} if str(self.exe) in argv else set()
                return launch(argv)

            with patch.object(run_title, "main", side_effect=reproduce):
                self.assertEqual(check_emulation_fix.main(), 0)
            self.assertEqual(self.launches, ["target", "target", "control", "control"] * 2)

    def test_skipped_or_unselected_meson_test_blocks_launch(self) -> None:
        logs = self.root / "meson-logs"
        logs.mkdir()
        data = logs / f"{self.root.name}.json"
        with patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0)):
            for name, result in (("other", "OK"), ("host-example", "SKIP")):
                data.write_text(json.dumps({"name": "cxbx:" + name, "result": result}))
                with self.assertRaisesRegex(ValueError, "no passing Meson result"):
                    check_emulation_fix.build_and_test(self.root, ["host-example"], self.root)

    def test_scanout_windows_require_a_matching_timing_source(self) -> None:
        attempts = json.loads(self.baseline.read_bytes())["attempts"]
        path = self.baseline.parent / attempts[-1]["summary"]
        a, b = compare_runs.load(path), compare_runs.load(path)
        for run in (a, b):
            run["provenance"]["host"] = "machine"
            run["frame_profile"] = {"scanout_windows_ms": [17, 16, 18]}
        self.assertEqual(compare_runs.timing(a)["frame"]["median"], 17)
        self.assertEqual(compare_runs.compare(a, b, 5)["verdict"], "match")
        b["frame_profile"]["scanout_windows_ms"] = [20, 20, 20]
        self.assertEqual(compare_runs.compare(a, b, 5)["verdict"], "different")
        b["log"]["frame_windows_ms"] = [
            {"frame": 17, "replay": 0, "apply": 0, "other": 0, "cpu_draw": 0}
        ] * 3
        self.assertIn("different frame timing sources", compare_runs.compare(a, b, 5)["reasons"])

    def test_crc_range_requires_all_requested_frames(self) -> None:
        attempts = json.loads(self.baseline.read_bytes())["attempts"]
        path = self.baseline.parent / attempts[-1]["summary"]
        a, b = compare_runs.load(path), compare_runs.load(path)
        for run in (a, b):
            run["settings"]["crc_range"] = [7, 8]
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "inconclusive")
        for run in (a, b):
            frames = run["log"]["nv2a_crc"]
            frames.append(dict(frames[0], frame=8))
        frames.append(dict(frames[0], frame=9))
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "match")
        frames[1]["crc32"] = "0x0000000C"
        self.assertEqual(compare_runs.compare(a, b)["first_frame"], 8)
        b["settings"]["crc_range"] = [7, 7]
        self.assertEqual(compare_runs.compare(a, b)["verdict"], "inconclusive")

    def test_invalid_crc_range_cannot_weaken_a_control(self) -> None:
        original = self.plan.read_text()
        for bounds in ("[5, 4]", "[-1, 0]", "[true, 2]", "[]", "[0, 1, 2]"):
            self.plan.write_text(original + f"crc_range = {bounds}\n")
            with self.assertRaisesRegex(ValueError, "crc_range"):
                compatibility.scenarios(self.plan)

    def test_recovered_target_becomes_a_strict_control(self) -> None:
        code, recovered = self.candidate()
        self.assertEqual(code, 0)
        self.broken.add("target")
        code, _ = self.batch("later", "--baseline", str(recovered))
        self.assertEqual(code, 1)

    def test_requires_named_target_and_passing_control(self) -> None:
        for args in (
            ("--fix-target", "target"),
            ("--baseline", str(self.baseline), "--fix-target", "unknown"),
            ("--baseline", str(self.baseline), "--fix-target", "control"),
        ):
            with self.subTest(args=args):
                self.assertEqual(self.batch("invalid", *args)[0], 2)
                self.assertEqual(self.launches, [])

    def test_reject_mixed_missing_and_duplicate_baseline_evidence_before_launch(self) -> None:
        original = self.baseline.read_bytes()
        for key, value in (("status", "pass"), ("status", "inconclusive"), ("attempt", 2)):
            with self.subTest(key=key, value=value):
                baseline = json.loads(original)
                baseline["attempts"][0][key] = value
                self.baseline.write_text(json.dumps(baseline))
                self.assertEqual(self.candidate()[0], 2)
                self.assertEqual(self.launches, [])
        baseline = json.loads(original)
        baseline["attempts"].pop()
        self.baseline.write_text(json.dumps(baseline))
        self.assertEqual(self.candidate()[0], 2)
        self.assertEqual(self.launches, [])
