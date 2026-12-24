# SPDX-License-Identifier: MIT
"""Verify audio evidence and bisect decisions without needing a live playback device."""

import io
import math
import struct
import sys
import unittest
from pathlib import Path
from typing import Any
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import audio_level
import audio_regression
import compare_runs
import regression_gate


def sine(third: float) -> audio_level.Recording:
    rate = 48000
    phase = 2 * math.pi * 1000 / rate
    values = [
        int(8192 * (math.sin(i * phase) + third * math.sin(3 * i * phase)))
        for i in range(rate // 2)
    ]
    fmt = audio_level.decode_format(struct.pack("<HHIIHHH", 1, 1, rate, rate * 2, 2, 16, 0))
    return audio_level.Recording(fmt, struct.pack(f"<{len(values)}h", *values))


class AudioRegressionTests(unittest.TestCase):
    def test_quiet_streak_requires_consecutive_progress_after_sound(self) -> None:
        audio = {
            "recorded": True,
            "duration_seconds": 9.9,
            "second_levels": [
                {"second": i, "rms_db": -20 if i in (2, 8) else -90} for i in range(10)
            ],
        }
        run: dict[str, Any] = {
            "settings": {
                "audio_source": "process",
                "audio_checks": {
                    "min_present_seconds": 2,
                    "max_quiet_present_seconds": 2,
                },
            },
            "log": {"presents": {"count": 10}, "audio_present_bins": [0, 1, 2, 3, 4, 6, 7, 8, 9]},
            "audio": audio,
        }
        self.assertEqual(audio_regression.check(run), ([], []))
        run["log"]["audio_present_bins"].append(5)
        self.assertEqual(audio_regression.check(run), ([], ["quiet during presentation for 5 s"]))
        with self.assertRaises(ValueError):
            audio_regression.validate({"max_quiet_present_seconds": 2})

    def test_only_active_seconds_with_present_progress_count(self) -> None:
        run: dict[str, Any] = {
            "settings": {"audio_source": "process", "audio_checks": {"min_present_seconds": 2}},
            "log": {"presents": {"count": 10}, "audio_present_bins": [0, 0, 2, 3]},
            "audio": {
                "recorded": True,
                "duration_seconds": 3.9,
                "second_levels": [
                    {"second": i, "rms_db": db} for i, db in enumerate((-20, -30, -85, -30))
                ],
            },
        }
        self.assertEqual(audio_regression.check(run), ([], ["audio during presentation 1 s < 2 s"]))
        run["log"]["audio_present_bins"].append(1)
        self.assertEqual(audio_regression.check(run), ([], []))
        run["log"]["presents"]["invalid"] = True
        self.assertTrue(audio_regression.check(run)[0])
        run["log"]["presents"].pop("invalid")
        run["settings"]["audio_source"] = "endpoint"
        self.assertTrue(audio_regression.check(run)[0])

    def test_driver_thread_names_do_not_change_successful_runs(self) -> None:
        baseline, candidate = self.report(), self.report()
        counts = {"406D1388": 1}
        candidate["log"]["exception_codes"] = counts
        self.assertEqual(compare_runs.compare(baseline, candidate)["verdict"], "match")
        self.assertIn("406D1388", candidate["log"]["exception_codes"])
        candidate["log"]["batch_exit"] = 0x406D1388
        self.assertEqual(compare_runs.compare(baseline, candidate)["verdict"], "different")
        candidate["log"]["batch_exit"] = 0
        counts["C0000005"] = 1
        self.assertIn("exception_codes", compare_runs.compare(baseline, candidate)["changes"])

    def test_primed_capture_requires_helper_readiness(self) -> None:
        for header in (b"PCM16 48000 2\n", b""):
            helper = Mock(
                stdin=io.BytesIO(),
                stdout=io.BytesIO(header + bytes(480)),
                stderr=io.BytesIO(b"prime_ms=3150"),
            )
            helper.wait.return_value = 0
            with patch("audio_level.subprocess.Popen", return_value=helper) as spawn:
                recorder = audio_level.ProcessRecorder(Path("helper"), 1234, prime=True)
                if header:
                    recorder.start()
                    self.assertEqual(len(recorder.stop().pcm), 480)
                else:
                    with self.assertRaises(audio_level.AudioCaptureError):
                        recorder.start()
                self.assertEqual(spawn.call_args.args[0], ["helper", "1234", "--prime"])
                self.assertEqual(recorder.diagnostic, "prime_ms=3150")

    def test_process_loopback_delivers_pcm_and_rejects_truncation(self) -> None:
        pcm = struct.pack("<hh", 100, -100) * 64
        for data in (pcm, pcm[:-1]):
            helper = Mock(
                stdin=io.BytesIO(),
                stdout=io.BytesIO(b"PCM16 48000 2\n" + data),
                stderr=io.BytesIO(),
            )
            helper.wait.return_value = 0
            with patch("audio_level.subprocess.Popen", return_value=helper) as spawn:
                capture = audio_level.ProcessRecorder(Path("test-helper"), 1234)
                capture.start()
                self.assertEqual(spawn.call_args.args[0], ["test-helper", "1234"])
                if data == pcm:
                    recording = capture.stop()
                    self.assertEqual(recording.format, audio_level.AudioFormat(2, 48000, "h"))
                    self.assertEqual(recording.pcm, data)
                else:
                    with self.assertRaises(audio_level.AudioCaptureError):
                        capture.stop()
                self.assertTrue(helper.stdin.closed)

    def test_unavailable_playback_makes_tone_evidence_inconclusive(self) -> None:
        run = self.report()
        run["log"]["silent_audio"] = "host playback unavailable"
        self.assertEqual(audio_regression.check(run), (["host playback unavailable"], []))
        run["settings"]["audio_checks"] = {"max_underruns": 0}
        self.assertEqual(audio_regression.check(run), ([], []))

    def test_process_loopback_detects_lost_whole_packets(self) -> None:
        helper = Mock(
            stdin=io.BytesIO(),
            stdout=io.BytesIO(b"PCM16 48000 2\n" + bytes(192000)),
            stderr=io.BytesIO(),
        )
        helper.wait.return_value = 0
        with patch("audio_level.subprocess.Popen", return_value=helper):
            capture = audio_level.ProcessRecorder(Path("test-helper"), 1234)
            capture.start()
            capture.started -= 3
            with self.assertRaisesRegex(audio_level.AudioCaptureError, "incomplete process audio"):
                capture.stop()

    def report(self, third: float = 0.0) -> dict[str, Any]:
        wave = sine(third)
        expected = audio_level.parse_tone_expectations(
            [{"name": "reference", "hz": 1000, "max_thd_percent": 3}]
        )
        return {
            "provenance": {"xbe": "probe", "exe": "launcher", "dll": "runtime"},
            "settings": {
                "audio_checks": {
                    "min_active_seconds": 1,
                    "max_peak_db": -1,
                    "max_underruns": 0,
                    "tones": "fixture",
                },
                "checkpoints": ["done"],
            },
            "audio": {
                "recorded": True,
                **wave.summary(),
                "tone_checks": audio_level.check_tones(wave, expected),
            },
            "log": {"batch_exit": 0, "checkpoints": ["done"]},
            "trace": {"status": "ok", "dropped": 0, "counts": {"audio_submit": 1}},
        }

    def test_detect_harmonics_without_changing_the_fundamental(self) -> None:
        clean, distorted = self.report(), self.report(0.1)
        self.assertEqual(audio_regression.check(clean), ([], []))
        failures = audio_regression.check(distorted)[1]
        self.assertEqual(len(failures), 1)
        self.assertIn("thd_percent", failures[0])
        self.assertIn("10.0", failures[0])
        self.assertEqual(compare_runs.compare(clean, distorted)["verdict"], "different")
        self.assertEqual(compare_runs.compare(distorted, clean)["verdict"], "inconclusive")
        self.assertIsNone(audio_level.harmonic_distortion([], 48000, 1000))

    def test_silence_excessive_peak_and_underrun_are_independent(self) -> None:
        baseline = self.report()
        for key, value in (("active_seconds", 0), ("peak_db", 0)):
            candidate = self.report()
            candidate["audio"][key] = value
            self.assertEqual(compare_runs.compare(baseline, candidate)["verdict"], "different")
        candidate = self.report()
        candidate["trace"]["counts"]["audio_underrun"] = 1
        self.assertEqual(compare_runs.compare(baseline, candidate)["verdict"], "different")
        candidate["trace"]["dropped"] = 1
        self.assertEqual(compare_runs.compare(baseline, candidate)["verdict"], "inconclusive")

    def test_missing_audio_cannot_pass(self) -> None:
        run = self.report()
        issue = "incomplete process audio: 8.44 of 13.62 s"
        interrupted = {**run, "audio": {"recorded": False, "error": issue}}
        self.assertEqual(audio_regression.check(interrupted), ([issue], []))
        for key in ("recorded", "tone_checks", "peak_db", "active_seconds"):
            with self.subTest(key=key):
                copy = dict(run["audio"])
                del copy[key]
                self.assertTrue(audio_regression.check({**run, "audio": copy})[0])
        for policy in (
            {},
            {"max_peak_db": math.nan},
            {"min_active_seconds": 0},
            {"max_underruns": False},
        ):
            with self.assertRaises(ValueError):
                audio_regression.validate(policy)


class GateTests(unittest.TestCase):
    def test_related_suites_and_conservative_fallback(self) -> None:
        tests = set(regression_gate.DEFAULT_TESTS) | {
            "host-nv2a-device-state",
            "host-vsh-recompiler",
            "host-d3d-present",
            "host-dsound-voice-model",
            "host-null-audio",
            "host-guest-file-path",
            "host-launcher-session",
            "host-nvnet",
        }
        selected = regression_gate.select_tests(
            ["src/cxbx/src/hle/d3d8/vulkan/combiner.frag", "tests/suite/probes/ds_notify/main.cpp"],
            tests,
        )
        self.assertIn("host-vsh-recompiler", selected)
        self.assertIn("host-nv2a-device-state", selected)
        self.assertIn("host-dsound-voice-model", selected)
        self.assertIn("host-null-audio", selected)
        self.assertNotIn("host-guest-file-path", selected)
        self.assertEqual(selected, sorted(set(selected)))
        selected = regression_gate.select_tests(["kernel/a.cpp", "hle/xapi/b.cpp"], tests)
        self.assertIn("host-guest-file-path", selected)
        self.assertIn("host-launcher-session", selected)
        self.assertNotIn("host-nvnet", selected)
        for path in ("meson.build", "include/shared.h"):
            self.assertEqual(regression_gate.select_tests([path], tests), sorted(tests))

    def test_staged_paths_and_worktree_paths_are_separate(self) -> None:
        with patch("regression_gate.subprocess.check_output", return_value=b"a b.cpp\0") as git:
            self.assertEqual(regression_gate.changed_files(True), ["a b.cpp"])
            self.assertIn("--cached", git.call_args.args[0])
            self.assertEqual(git.call_count, 1)
        with patch("regression_gate.subprocess.check_output", side_effect=[b"a.cpp\0", b"b.cpp\0"]):
            self.assertEqual(regression_gate.changed_files(False), ["a.cpp", "b.cpp"])

    def test_mixed_results_and_invalid_evidence_skip_bisection(self) -> None:
        passed = {"name": "demo", "status": "pass", "comparison": {"verdict": "match"}}
        failed = {"name": "demo", "status": "different", "comparison": {"verdict": "different"}}
        for runs, code in (
            ([passed], 0),
            ([failed, failed], 1),
            ([passed, failed], 2),
            ([], 2),
            ([{**failed, "comparison": {"verdict": "inconclusive"}}], 2),
        ):
            self.assertEqual(regression_gate.classify({"attempts": runs}), code)
        with patch.object(regression_gate, "check", return_value=2):
            self.assertEqual(regression_gate.main(["--bisect"]), 125)
            self.assertEqual(regression_gate.main(["--pre-commit"]), 2)
