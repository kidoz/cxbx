"""Behavior checks for the Python build, CI and capture entry points."""

import array
import ctypes
import io
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import wave
import xml.etree.ElementTree as ET
import zlib
from contextlib import redirect_stdout
from pathlib import Path
from types import SimpleNamespace
from typing import TextIO, cast
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
for directory in (
    ROOT / "tools",
    ROOT / ".github/scripts",
    ROOT / "tests/host",
    ROOT / "tools/xtest",
):
    sys.path.insert(0, str(directory))

import clang_tidy_diff  # noqa: E402
import run_native_asan  # noqa: E402
import run_vulkan_validation  # noqa: E402

import audio_level  # noqa: E402
import capture_window  # noqa: E402
import launch_temp  # noqa: E402
import process_profile  # noqa: E402
import xdk_build  # noqa: E402
import xtest  # noqa: E402


class ScriptTests(unittest.TestCase):
    @unittest.skipUnless(sys.platform == "win32", "Windows process counters")
    def test_guest_process_snapshot(self) -> None:
        stats = process_profile.snapshot(os.getpid())
        self.assertGreaterEqual(stats["peak_working_set_bytes"], stats["working_set_bytes"])
        self.assertGreater(stats["working_set_bytes"], 0)
        self.assertGreater(stats["private_bytes"], 0)
        self.assertGreaterEqual(stats["user_ms"] + stats["kernel_ms"], 0)
        with self.assertRaises(OSError):
            process_profile.snapshot(0)

    def test_diff_ranges_exclude_deletions_and_headers(self) -> None:
        self.assertEqual(
            clang_tidy_diff.changed_ranges(
                "+++ b/src/a.cpp\n@@ -1 +4,2 @@\n@@ -8,2 +9,0 @@\n@@ -11 +12 @@\n"
                "+++ b/src/a.h\n@@ -1 +2 @@\n+++ b/tests/empty.cpp\n@@ -1 +0,0 @@\n"
            ),
            {"src/a.cpp": [[4, 5], [12, 12]]},
        )

    def test_tidy_receives_unescaped_json_and_only_compiled_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cxbx scripts ") as temp:
            root = Path(temp)
            (root / "compile_commands.json").write_text(
                json.dumps([{"directory": str(root), "file": "src/a.cpp"}]), encoding="utf-8"
            )
            diff = "+++ b/src/a.cpp\n@@ -1 +2,3 @@\n+++ b/src/b.cpp\n@@ -1 +1 @@\n"
            with patch.object(clang_tidy_diff.subprocess, "run") as run:
                run.return_value = subprocess.CompletedProcess([], 0, diff)
                clang_tidy_diff.analyze(root, "base", "HEAD", root)
                command = run.call_args_list[-1].args[0]
                filters = json.loads(command[2].removeprefix("--line-filter="))
                self.assertEqual(filters, [{"name": str(root / "src/a.cpp"), "lines": [[2, 4]]}])
                self.assertEqual(command[4:], [str(root / "src/a.cpp")])

    def test_xdk_assets_flags_and_vc7_fallback(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cxbx xdk ") as temp:
            root = Path(temp)
            source, output, xdk = root / "probes/example", root / "output", root / "sdk"
            source.mkdir(parents=True)
            (source / "probe.xap").write_text(r"File = bin\probe.wav;", encoding="ascii")
            for tool in ("vc7/CL.Exe", "vc7/Link.Exe", "imagebld.exe"):
                path = xdk / "xbox/bin" / tool
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            output.mkdir()
            (output / "probe.xsb").write_bytes(b"\x01\xff")
            (output / "probe.xwb").write_bytes(b"\x02\x00")
            media = xdk / "Samples/Xbox/Video/SimpleXMV/Media/Videos/test.xmv"
            media.parent.mkdir(parents=True)
            media.write_bytes(b"movie")
            spec = xdk_build.BuildSpec(
                "0xFFFF0001",
                ("d3d8.lib",),
                shader=True,
                sound_banks=True,
                video=True,
                makespace=True,
                image_map=False,
            )
            with patch.object(xdk_build, "run") as run:
                xdk_build.build(source, output, xdk, spec, True)
                commands = [call.args[0] for call in run.call_args_list]
            self.assertEqual(len(commands), 5)
            self.assertIn("/DCXBX_MAKESPACE_CPP", commands[2])
            self.assertIn(f"/I{root / 'common'}", commands[2])
            self.assertIn(f"/I{output}", commands[2])
            self.assertTrue(
                commands[2][0].endswith("vc7\\CL.Exe")
                if os.name == "nt"
                else commands[2][0].endswith("vc7/CL.Exe")
            )
            self.assertFalse(any(arg.startswith("/MAP:") for arg in commands[-1]))
            self.assertEqual((output / "Media/Videos/Test.xmv").read_bytes(), b"movie")
            self.assertIn("0x01, 0xFF,", (output / "probe_banks.h").read_text())
            with wave.open(str(output / "probe.wav"), "rb") as wav:
                self.assertEqual(
                    (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()), (1, 2, 22050)
                )
                self.assertEqual(wav.readframes(256), bytes(512))

    def test_xdk_tools_preserve_target_libraries(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            host = root / "host"
            target = root / "target"
            for name in ("vc71/CL.Exe", "vc71/Link.Exe", "imagebld.exe"):
                path = host / "xbox/bin" / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            spec = xdk_build.BuildSpec("1", ("d3d8.lib",), makespace=True)
            with patch.object(xdk_build, "run") as run:
                xdk_build.build(root, root / "bin", target, spec, True, xdk_tools=host)
            compile_cmd, link, image = [call.args[0] for call in run.call_args_list]
            for command in (compile_cmd, link, image):
                self.assertTrue(Path(command[0]).is_relative_to(host / "xbox/bin"))
            self.assertIn(f"/I{target / 'xbox/include'}", compile_cmd)
            self.assertIn("/DCXBX_MAKESPACE_CPP", compile_cmd)
            self.assertIn(f"/LIBPATH:{target / 'xbox/lib'}", link)

    def test_mixed_xdk_gate_respects_explicit_sdk(self) -> None:
        spec = xdk_build.BuildSpec("1", (), library_version="4627")
        with (
            patch.dict(os.environ, CXBX_XDK_ROOT="host sdk", CXBX_XDK_4627="older sdk"),
            patch.object(xdk_build, "build") as build,
            patch.object(sys, "argv", ["build.py"]),
        ):
            self.assertEqual(xdk_build.main(__file__, spec), 0)
            self.assertEqual(build.call_args.args[2], Path("older sdk").resolve())
            self.assertEqual(build.call_args.kwargs["xdk_tools"], Path("host sdk").resolve())
            sys.argv.extend(["--xdk", "explicit"])
            self.assertEqual(xdk_build.main(__file__, spec), 0)
            self.assertEqual(build.call_args.args[2], Path("explicit").resolve())
            self.assertIsNone(build.call_args.kwargs["xdk_tools"])

    def test_xdk_compiler_failure_stops_before_link(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in ("vc71/CL.Exe", "vc71/Link.Exe", "imagebld.exe"):
                path = root / "xbox/bin" / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            with patch.object(
                xdk_build, "run", side_effect=subprocess.CalledProcessError(2, "cl")
            ) as run:
                with self.assertRaises(subprocess.CalledProcessError):
                    xdk_build.build(
                        root, root / "output", root, xdk_build.BuildSpec("1", ()), False
                    )
                self.assertEqual(run.call_count, 1)

    def test_mirrored_xdk_failure_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            log = Path(temp) / "run.log"
            log.write_text(
                "unrelated diagnostics\nXT| CHK  sample.flag expect=1 got=0 FAIL\n"
                "XT| #result sample verdict=PASS checks=1 fail=0\n",
                encoding="utf-8",
            )
            result = xtest.ProbeResult("sample")
            xtest.parse_trace(xtest.dbgprint_trace(log), result)
            self.assertEqual(result.fail_names, ["sample.flag"])
            self.assertFalse(result.passed())

    def test_launch_cleanup_retries_busy_guest(self) -> None:
        remove = launch_temp.shutil.rmtree
        attempts = 0

        def remove_after_exit(path: Path) -> None:
            nonlocal attempts
            attempts += 1
            if attempts == 1:
                raise PermissionError("guest still exiting")
            remove(path)

        with patch.object(launch_temp.shutil, "rmtree", side_effect=remove_after_exit):
            with launch_temp.launch_directory("cxbx-test-") as directory:
                (directory / "guest.exe").touch()
        self.assertEqual(attempts, 2)
        self.assertFalse(directory.exists())

    def test_gate_forwards_audio_source(self) -> None:
        success = subprocess.CompletedProcess([], 0, stdout="", stderr="")
        for options, expected in (([], "endpoint"), (["--audio-source", "process"], "process")):
            with (
                self.subTest(source=expected),
                patch.object(sys, "argv", ["xtest.py", "gate", *options]),
                patch.object(xtest, "load_config", return_value={"emulator": {"cxbx": {}}}),
                patch.object(xtest.subprocess, "run", return_value=success),
                patch.object(xtest, "cmd_run", return_value=0) as run,
                redirect_stdout(io.StringIO()),
            ):
                self.assertEqual(xtest.main(), 0)
                args = run.call_args.args[1]
                self.assertEqual(args.audio_source, expected)
                self.assertTrue(args.all)
                self.assertFalse(args.no_build)

    def test_cxbx_trace_and_process_must_both_succeed(self) -> None:
        for channel, code, timeout, failure in (
            ("trace", 0, False, ""),
            ("trace", None, True, "timeout"),
            ("trace", 1, False, "exit code 1"),
            ("mirror", None, True, "timeout"),
            ("missing", None, True, "timeout"),
            ("mirror", 0, False, ""),
        ):
            with self.subTest(channel=channel, code=code), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                trace, log = root / "sample.trace", root / "run.log"
                text = "#result sample verdict=PASS checks=1 fail=0"
                if channel == "trace":
                    trace.write_text(text, encoding="utf-8")
                elif channel == "mirror":
                    log.write_text("XT| " + text, encoding="utf-8")
                cfg = {"paths": {"suite_dir": temp}, "emulator": {"cxbx": {}}}
                args = SimpleNamespace(
                    emulator="cxbx",
                    probe=["sample"],
                    timeout=1,
                    host_channel=[],
                    all=True,
                    no_build=True,
                    update_golden=True,
                    golden_values=False,
                    capability=None,
                )
                run = xtest.RunResult(trace, log, code, timeout)
                with (
                    patch.object(xtest, "OUT_DIR", root),
                    patch.object(xtest.CxbxAdapter, "run", return_value=run) as launch,
                    redirect_stdout(io.StringIO()) as console,
                ):
                    self.assertEqual(xtest.cmd_run(cfg, args), int(bool(failure)))
                launch.assert_called_once()
                self.assertEqual((root / "golden/cxbx/sample.golden").exists(), not failure)
                report = ET.parse(root / "results.xml").getroot()
                self.assertEqual(report.get("failures"), str(int(bool(failure))))
                if failure:
                    self.assertIn(failure, console.getvalue())
                    self.assertIn(failure, report.find("testcase/failure").get("message"))

    def test_cxbx_log_cleanup_only_retries_transient_sharing_errors(self) -> None:
        busy = PermissionError("guest still closing")
        busy.winerror = 32
        with patch.object(xtest.time, "sleep") as pause, patch.object(Path, "unlink") as unlink:
            unlink.side_effect = [busy, None]
            xtest._clear_probe_output(Path("run.log"))
            pause.assert_called_once()
            unlink.side_effect = PermissionError("denied")
            with self.assertRaises(PermissionError):
                xtest._clear_probe_output(Path("run.log"))
            pause.assert_called_once()
            unlink.side_effect = busy
            with self.assertRaises(PermissionError):
                xtest._clear_probe_output(Path("run.log"))
            self.assertEqual(pause.call_count, 21)

    def test_cxbx_timeout_stops_only_owned_launcher(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            cfg = {
                "paths": {"suite_dir": temp},
                "emulator": {"cxbx": {"exe": "launcher.exe", "run_args": ["{xbe}"]}},
            }
            with patch.object(xtest.subprocess, "Popen") as popen:
                child = popen.return_value
                child.wait.side_effect = [subprocess.TimeoutExpired("launcher.exe", 1), 1]
                child.poll.return_value = None
                result = xtest.CxbxAdapter(cfg).run("sample", 1)
                self.assertTrue(result.timed_out)
                self.assertIsNone(result.exit_code)
                child.kill.assert_called_once_with()
                self.assertEqual(child.wait.call_count, 2)
                popen.assert_called_once()

    def test_probe_discovery_and_python_launch(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            probe = root / "probes/example"
            (probe / "bin").mkdir(parents=True)
            (probe / "build.py").touch()
            (probe / "bin/default.xbe").touch()
            self.assertEqual(xtest.discover_probes(root), ["example"])
            with patch.object(xtest.subprocess, "run") as run:
                run.return_value = subprocess.CompletedProcess([], 0, "OK", "")
                self.assertEqual(
                    xtest.build_probe({"paths": {"suite_dir": str(root)}}, "example"), (True, "OK")
                )
                self.assertEqual(run.call_args.args[0], [sys.executable, str(probe / "build.py")])
                run.side_effect = subprocess.TimeoutExpired("builder", 600)
                self.assertFalse(
                    xtest.build_probe({"paths": {"suite_dir": str(root)}}, "example")[0]
                )

    def test_golden_mismatch_fails_console_and_junit(self) -> None:
        with tempfile.TemporaryDirectory() as temp, redirect_stdout(io.StringIO()):
            root = Path(temp)
            result = xtest.ProbeResult("example")
            result.trace_text = "#result example verdict=PASS checks=2 fail=0"
            xtest.parse_trace(result.trace_text, result)
            xtest.golden_compare(root, "cxbx", result, True, False)
            self.assertTrue(xtest.print_report([result], "cxbx"))
            result.trace_text = "#result example verdict=PASS checks=1 fail=0"
            xtest.golden_compare(root, "cxbx", result, False, False)
            self.assertFalse(xtest.print_report([result], "cxbx"))
            with patch.object(xtest, "OUT_DIR", root):
                xtest.write_junit([result], "cxbx")
            report = xtest.ET.parse(root / "results.xml").getroot()
            self.assertEqual(report.attrib["failures"], "1")
            self.assertIsNotNone(report.find("testcase/failure"))

    def test_endpoint_cleanup_before_com_shutdown(self) -> None:
        events: list[str] = []

        def created(*args: object) -> int:
            ctypes.cast(args[-1], ctypes.POINTER(ctypes.c_void_p))[0] = 123
            return 0

        com = SimpleNamespace(
            CoInitializeEx=lambda mode, flags: 0,
            CoCreateInstance=created,
            CoUninitialize=lambda: events.append("shutdown"),
        )

        def release(obj: ctypes.c_void_p) -> None:
            if obj.value:
                events.append(f"release {obj.value}")

        with (
            patch.object(audio_level, "_com_library", return_value=com),
            patch.object(audio_level, "_method", return_value=lambda *args: -1),
            patch.object(audio_level, "_release", side_effect=release),
            self.assertRaisesRegex(audio_level.AudioCaptureError, "GetDefaultAudioEndpoint"),
        ):
            audio_level.LoopbackCapture()
        self.assertEqual(events, ["release 123", "shutdown"])

    def test_isolated_endpoint_converts_worker_exit_to_probe_error(self) -> None:
        for header, code, body in [
            (b"", 3, b""),
            (b"ready\n", 4, b""),
            (b"ready\n", 0, b"2 48000 h\n\x01"),
        ]:
            with (
                self.subTest(header=header, code=code),
                patch.object(audio_level.subprocess, "Popen") as start,
            ):
                worker = start.return_value
                worker.stdout = io.BytesIO(header)
                worker.returncode = code
                worker.communicate.return_value = (body, b"")
                recorder = audio_level.IsolatedRecorder()
                with self.assertRaises(audio_level.AudioCaptureError):
                    recorder.start()
                    recorder.stop()
                worker.communicate.assert_called_once()

    def test_isolated_endpoint_stops_stalled_worker(self) -> None:
        with patch.object(audio_level.subprocess, "Popen") as start:
            proc = start.return_value
            proc.stdout = io.BytesIO(b"ready\n")
            proc.communicate.side_effect = [subprocess.TimeoutExpired("capture", 7), (b"", b"")]
            recorder = audio_level.IsolatedRecorder()
            recorder.start()
            with self.assertRaisesRegex(audio_level.AudioCaptureError, "timed out"):
                recorder.stop()
            proc.kill.assert_called_once()
            self.assertEqual(proc.communicate.call_count, 2)
            self.assertIsNone(recorder.process)

    def test_isolated_endpoint_pcm_round_trip(self) -> None:
        with patch.object(audio_level.subprocess, "Popen") as start:
            worker = start.return_value
            worker.stdout = io.BytesIO(b"ready\r\n")
            worker.returncode = 0
            samples = b"\n\x00\r\x00"
            worker.communicate.return_value = (b"2 48000 h\r\n" + samples, b"")
            recorder = audio_level.IsolatedRecorder()
            recorder.start()
            recording = recorder.stop()
            self.assertEqual(recording.pcm, samples)
            self.assertEqual(recording.frames, 1)
            self.assertEqual(recording.format, audio_level.AudioFormat(2, 48000, "h"))

    def test_process_tones_follow_only_the_launched_guest(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            probe = root / "probes/example"
            (probe / "bin").mkdir(parents=True)
            (probe / "probe.toml").write_text('[[audio_tone]]\nname = "ref"\nhz = 1000\n')
            adapter = xtest.CxbxAdapter(
                {
                    "paths": {"suite_dir": temp},
                    "emulator": {
                        "cxbx": {"exe": "launcher.exe", "build_dir": temp, "run_args": []}
                    },
                }
            )
            with (
                patch.object(xtest.subprocess, "Popen") as launch,
                patch.object(xtest, "child_guest_pid", return_value=321) as find,
                patch.object(xtest, "ProcessRecorder") as capture,
                patch.object(xtest, "Recorder") as endpoint,
            ):
                proc = launch.return_value
                proc.pid = 123
                proc.wait.return_value = proc.poll.return_value = 0
                capture.return_value.stop.return_value = audio_level.Recording(
                    audio_level.AudioFormat(2, 48000, "h"), bytes(48000 * 4)
                )

                def run() -> list[str]:
                    result, lines = xtest.run_with_audio(
                        adapter, "example", 25, None, root, audio_source="process"
                    )
                    self.assertEqual(result.exit_code, 0)
                    return lines

                self.assertEqual(run(), ["AUDIO segments expect=1 got=0 FAIL"])
                find.assert_called_once_with(123, timeout=5)
                capture.assert_called_once_with(root / "tests/host/process_loopback.exe", 321)
                capture.return_value.start.assert_called_once()
                capture.return_value.stop.assert_called_once()
                capture.return_value.start.side_effect = audio_level.AudioCaptureError(
                    "unavailable"
                )
                self.assertEqual(run(), ["AUDIO capture FAIL: unavailable"])
                find.return_value = None
                self.assertEqual(run(), ["AUDIO capture FAIL: guest process not found"])
                self.assertEqual(launch.call_count, 3)
                capture.return_value.stop.assert_called_once()
                endpoint.assert_not_called()
                self.assertFalse((probe / "bin/audio.wav").exists())

    def test_audio_tone_tables_are_checked_against_the_recording(self) -> None:
        run = lambda name, timeout, env: xtest.RunResult(Path("t"), Path("l"), 0, False)  # noqa: E731
        adapter = SimpleNamespace(run=run)
        silent = audio_level.Recording(audio_level.AudioFormat(2, 44100, "h"), bytes(44100 * 4))
        fake = SimpleNamespace(start=lambda: None, stop=lambda: silent)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            probe = root / "probes/example"
            (probe / "bin").mkdir(parents=True)
            (probe / "probe.toml").write_text(
                '[[audio_tone]]\nname = "ref"\nhz = 1000\n', encoding="utf-8"
            )
            self.assertEqual(
                xtest.probe_audio_tones(root, "example"), [{"name": "ref", "hz": 1000}]
            )
            # A silent recording holds no tone: the expectation fails by count.
            with patch.object(xtest, "Recorder", return_value=fake):
                result, lines = xtest.run_with_audio(adapter, "example", 25, None, root)
            self.assertEqual(result.exit_code, 0)
            self.assertEqual(lines, ["AUDIO segments expect=1 got=0 FAIL"])
            self.assertEqual(audio_level.failed(lines), 1)
            self.assertFalse((probe / "bin" / "audio.wav").exists())
            with patch.object(xtest, "Recorder", return_value=fake):
                xtest.run_with_audio(adapter, "example", 25, None, root, keep_audio=True)
            self.assertTrue((probe / "bin" / "audio.wav").exists())
            # No tables: the probe runs unrecorded.
            with patch.object(xtest, "Recorder") as recorder:
                _result, lines = xtest.run_with_audio(adapter, "missing", 25, None, root)
            self.assertEqual(lines, [])
            recorder.assert_not_called()
            # A machine without a render endpoint reports it instead of crashing.
            with patch.object(
                xtest, "Recorder", side_effect=audio_level.AudioCaptureError("no device")
            ):
                _result, lines = xtest.run_with_audio(adapter, "example", 25, None, root)
            self.assertEqual(lines, ["AUDIO capture FAIL: no device"])
            # A malformed tone table fails that probe's audio instead of
            # aborting the whole conformance run.
            (probe / "probe.toml").write_text(
                '[[audio_tone]]\nname = "bad"\nhz = -1\n', encoding="utf-8"
            )
            with patch.object(xtest, "Recorder") as recorder:
                _result, lines = xtest.run_with_audio(adapter, "example", 25, None, root)
            recorder.assert_not_called()
            self.assertEqual(len(lines), 1)
            self.assertTrue(lines[0].startswith("AUDIO config FAIL:"), lines)
            self.assertEqual(audio_level.failed(lines), 1)

            # A missing rel_to reference is a normal FAIL line, not StopIteration.
            samples = array.array(
                "h",
                (int(12000 * math.sin(2 * math.pi * 1000 * i / 44100)) for i in range(22050)),
            )
            recording = audio_level.Recording(
                audio_level.AudioFormat(1, 44100, "h"), samples.tobytes()
            )
            expectations = audio_level.parse_tone_expectations(
                [
                    {"name": "A", "hz": 1000.0, "rel_to": "B", "rel_db": -3.0},
                    {"name": "B", "hz": 1000.0},
                ]
            )
            lines = audio_level.check_tones(recording, expectations)
            self.assertTrue(any("missing FAIL" in line for line in lines), lines)
            self.assertGreaterEqual(audio_level.failed(lines), 1)

    def test_audio_recorder_closes_capture_after_start_timeout(self) -> None:
        released = threading.Event()
        closed = threading.Event()
        stopped = threading.Event()

        class SlowCapture:
            def __init__(self) -> None:
                self.format = audio_level.AudioFormat(1, 48000, "h")
                released.wait(2.0)

            def poll(self) -> bytes:
                return bytes(960)

            def stop(self) -> None:
                stopped.set()

            def close(self) -> None:
                closed.set()

        recorder = audio_level.Recorder()
        with patch.object(audio_level, "LoopbackCapture", SlowCapture):
            with self.assertRaises(audio_level.AudioCaptureError):
                recorder.start(timeout=0.01)
            released.set()
            self.assertTrue(closed.wait(2.0))
            self.assertTrue(stopped.is_set())
            assert recorder._thread is not None
            recorder._thread.join(2.0)
            self.assertFalse(recorder._thread.is_alive())

    def test_custom_adapter_does_not_use_a_shell(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "probes/example/bin").mkdir(parents=True)
            adapter = xtest.CustomAdapter({"paths": {"suite_dir": str(root)}}, "emu {xbe}")
            with patch.object(xtest.subprocess, "Popen") as popen:
                popen.return_value.wait.return_value = 0
                result = adapter.run("example", 5, None)
            self.assertEqual(result.exit_code, 0)
            args, kwargs = popen.call_args.args, popen.call_args.kwargs
            self.assertEqual(len(args), 1)
            self.assertIsInstance(args[0], str)
            self.assertIn(str(root / "probes/example/bin/default.xbe"), args[0])
            self.assertIs(kwargs["shell"], False)

    def test_png_channels_orientation_and_metrics(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "capture.png"
            pixels = bytes((0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0))
            capture_window.save_png(path, 2, 2, pixels)
            png = path.read_bytes()
            self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
            offset, compressed = 8, b""
            while offset < len(png):
                length = struct.unpack_from(">I", png, offset)[0]
                kind, data = png[offset + 4 : offset + 8], png[offset + 8 : offset + 8 + length]
                self.assertEqual(
                    struct.unpack_from(">I", png, offset + 8 + length)[0], zlib.crc32(kind + data)
                )
                if kind == b"IDAT":
                    compressed += data
                offset += length + 12
            self.assertEqual(zlib.decompress(compressed), b"\0\xff\0\0\0\xff\0\0\0\0\xff\0\0\0")
            self.assertEqual(
                capture_window.client_metrics(pixels, 2, 0, 0, 2, 2),
                "samples=1 nonblack=1.000000 colors=1 bbox=0,0,0,0",
            )

    @unittest.skipUnless(sys.platform == "win32", "Win32 capture integration")
    def test_capture_owned_offscreen_window(self) -> None:
        user = ctypes.WinDLL("user32", use_last_error=True)
        user.CreateWindowExW.restype = ctypes.c_void_p
        user.CreateWindowExW.argtypes = [
            ctypes.c_ulong,
            ctypes.c_wchar_p,
            ctypes.c_wchar_p,
            ctypes.c_ulong,
            ctypes.c_int,
            ctypes.c_int,
            ctypes.c_int,
            ctypes.c_int,
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_void_p,
        ]
        user.DestroyWindow.argtypes = [ctypes.c_void_p]
        hwnd = user.CreateWindowExW(
            0, "STATIC", "Capture test", 0x90000006, -30000, -30000, 128, 64, None, None, None, None
        )
        self.assertTrue(hwnd)
        try:
            with tempfile.TemporaryDirectory() as temp:
                destination = Path(temp) / "capture.png"
                result = capture_window.capture(os.getpid(), destination)
                self.assertTrue(result.startswith("SAVED "), result)
                self.assertIn("client=", result)
                self.assertTrue(destination.read_bytes().startswith(b"\x89PNG"))
                self.assertEqual(capture_window.capture(0x7FFFFFFF, destination), "NOWINDOW")
        finally:
            user.DestroyWindow(hwnd)

    def test_asan_failure_writes_result_and_retains_log(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            with patch.object(
                run_native_asan.subprocess,
                "run",
                side_effect=subprocess.CalledProcessError(3, "meson"),
            ):
                with self.assertRaises(subprocess.CalledProcessError):
                    run_native_asan.logged(["meson"], root / "compile.log", {})
            self.assertTrue((root / "compile.log").is_file())
            with patch.object(
                sys,
                "argv",
                [
                    "asan",
                    "--source-directory",
                    temp,
                    "--build-directory",
                    temp,
                    "--diagnostics-directory",
                    temp,
                ],
            ):
                with patch.object(run_native_asan, "run_lane", side_effect=OSError("tool missing")):
                    self.assertEqual(run_native_asan.main(), 1)
            self.assertIn("status=failed\nmessage=tool missing", (root / "result.txt").read_text())

    def test_vulkan_requires_active_layer_and_continues_after_timeout(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "VkLayer_khronos_validation.json").touch()
            environment = dict(os.environ)

            def run(command: list[str], **kwargs: object) -> subprocess.CompletedProcess[str]:
                if command[-1] == "vertex":
                    raise subprocess.TimeoutExpired(command, 30)
                if "stdout" in kwargs and command[-1] != "index":
                    cast(TextIO, kwargs["stdout"]).write("VULKAN| Khronos validation active\n")
                return subprocess.CompletedProcess(command, 0)

            with patch.object(run_vulkan_validation.subprocess, "run", side_effect=run):
                with redirect_stdout(io.StringIO()) as output:
                    self.assertEqual(run_vulkan_validation.run_validation(root, root), 1)
            self.assertIn("FAIL: vertex", output.getvalue())
            self.assertIn("FAIL: index", output.getvalue())
            self.assertIn("PASS: present", output.getvalue())
            self.assertTrue((root / "present.log").is_file())
            self.assertEqual(dict(os.environ), environment)


if __name__ == "__main__":
    unittest.main()
