#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
xtest - build and run the Xbox-Original conformance/trace suite against any
emulator, and report where it diverges.

    python xtest.py list
    python xtest.py build [probe ...]
    python xtest.py run [--emulator cxbx] [--probe NAME ...] [--update-golden]
    python xtest.py run --emulator custom --cmd "myemu --run {xbe} --dout {rundir}"

Each probe is a self-checking nxdk test ROM that writes a structured trace to its
D: drive (see tests/suite/README.md). The runner parses that trace, applies the
probe's own PASS/FAIL verdicts, optionally diffs against a golden baseline, and
emits a console table + JUnit XML (out/results.xml).

The suite is emulator-agnostic: the built-in `cxbx` adapter is just one target.
Point `--emulator custom --cmd ...` at your own emulator to see exactly which
subsystem/behaviour is wrong.
"""

import argparse
import difflib
import os
import re
import shutil
import subprocess
import sys
import time
import tomllib
import xml.etree.ElementTree as ET
from collections.abc import Callable, Sequence
from pathlib import Path
from typing import Any, cast

HERE = Path(__file__).resolve().parent
TOOLS_DIR = HERE.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from audio_level import (  # noqa: E402
    AudioCaptureError,
    ProcessRecorder,
    parse_tone_expectations,
)
from audio_level import IsolatedRecorder as Recorder  # noqa: E402
from audio_level import check_tones as check_audio_tones  # noqa: E402
from audio_level import failed as audio_failed  # noqa: E402
from launch_temp import launch_directory  # noqa: E402
from run_title import child_guest_pid  # noqa: E402
from tool_config import (  # noqa: E402
    config_path_value,
    repo_root,
)
from tool_config import load_config as load_tool_config  # noqa: E402
from traceevt import decode_event_file  # noqa: E402
from tracegrammar import extract_prefixed_payload  # noqa: E402

OUT_DIR = HERE / "out"
Config = dict[str, Any]
CommandFunc = Callable[[Config, argparse.Namespace], int]


# --------------------------------------------------------------------------- #
# Config & discovery
# --------------------------------------------------------------------------- #


def load_config() -> Config:
    try:
        cfg = load_tool_config(required=True)
    except (FileNotFoundError, OSError) as e:
        sys.exit(str(e))

    paths = cast(Config, cfg.setdefault("paths", {}))
    suite_dir = config_path_value(
        cfg, "paths", "suite_dir", default=repo_root() / "tests" / "suite"
    )
    if suite_dir is not None:
        paths["suite_dir"] = str(suite_dir)
    for key in ("nxdk_dir", "msys2_bash"):
        value = config_path_value(cfg, "paths", key)
        if value is not None:
            paths[key] = str(value)

    emulator = cast(Config, cfg.setdefault("emulator", {}))
    cxbx = cast(Config, emulator.setdefault("cxbx", {}))
    for key in ("exe", "build_dir"):
        value = config_path_value(cfg, "emulator", "cxbx", key)
        if value is not None:
            cxbx[key] = str(value)
    return cfg


def discover_probes(suite_dir: Path) -> list[str]:
    """Every subdir of probes/ that has a build entry point, sorted by name.
    A Makefile means an nxdk probe; a build.py means an XDK-toolchain probe
    (built with the real XDK compiler so the image contains genuine XDK
    library code the HLE layer can hook)."""
    pdir = suite_dir / "probes"
    return sorted(
        d.name
        for d in pdir.iterdir()
        if d.is_dir() and ((d / "Makefile").exists() or (d / "build.py").exists())
    )


def probe_tags(suite_dir: Path, name: str) -> list[str]:
    """Capability tags a probe requires, from optional probes/<name>/probe.toml
    (`tags = ["nv2a", ...]`). No file -> no tags -> runs on every target."""
    p = suite_dir / "probes" / name / "probe.toml"
    if not p.exists():
        return []
    with open(p, "rb") as f:
        return [str(t) for t in tomllib.load(f).get("tags", [])]


def probe_env(suite_dir: Path, name: str) -> dict[str, str]:
    """Extra environment variables a probe needs at run time, from the optional
    `[env]` table in probes/<name>/probe.toml (e.g. the CXBX_* switches an
    XDK-linked probe needs; other emulators simply ignore them)."""
    p = suite_dir / "probes" / name / "probe.toml"
    if not p.exists():
        return {}
    with open(p, "rb") as f:
        return {str(k): str(v) for k, v in tomllib.load(f).get("env", {}).items()}


def probe_golden_mode(suite_dir: Path, name: str) -> str:
    """Return the probe's golden projection: verdicts (default) or values."""
    path = suite_dir / "probes" / name / "probe.toml"
    if not path.exists():
        return "verdicts"
    with open(path, "rb") as file:
        mode = str(tomllib.load(file).get("golden", "verdicts"))
    if mode not in {"verdicts", "values"}:
        raise ValueError(f"{path}: golden must be 'verdicts' or 'values'")
    return mode


def probe_golden_images(suite_dir: Path, name: str) -> list[dict[str, Any]]:
    """Image-golden entries from optional [[golden_image]] tables in
    probes/<name>/probe.toml. Each entry names a BMP artifact the emulator
    writes into %TEMP% during the run (e.g. a scanout dump); the runner
    compares it pixel-wise against golden/<emulator>/images/<probe>/<name>.

        [[golden_image]]
        artifact = "cxbx_fb1.bmp"     # file the emulator dumps into %TEMP%
        clean = "cxbx_fb*.bmp"        # glob of stale files to delete pre-run
                                      #   (defaults to the artifact name)
        max_channel_delta = 0         # per-channel tolerance (0 = exact)
        max_diff_fraction = 0.0       # fraction of pixels allowed above it
    """
    path = suite_dir / "probes" / name / "probe.toml"
    if not path.exists():
        return []
    with open(path, "rb") as file:
        entries = tomllib.load(file).get("golden_image", [])
    parsed = []
    for entry in entries:
        parsed.append(
            {
                "artifact": str(entry["artifact"]),
                "clean": str(entry.get("clean", entry["artifact"])),
                "max_channel_delta": int(entry.get("max_channel_delta", 0)),
                "max_diff_fraction": float(entry.get("max_diff_fraction", 0.0)),
            }
        )
    return parsed


def probe_audio_tones(suite_dir: Path, name: str) -> list[dict[str, Any]]:
    """`[[audio_tone]]` tables from probes/<name>/probe.toml: the sounds the run
    must produce, in order. The runner records the default render endpoint's
    loopback around the run and checks them against that recording (see
    tests/suite/README.md, "Audio expectations").
    """
    path = suite_dir / "probes" / name / "probe.toml"
    if not path.exists():
        return []
    with open(path, "rb") as file:
        return [dict(entry) for entry in tomllib.load(file).get("audio_tone", [])]


def target_capabilities(cfg: Config, args: argparse.Namespace) -> set[str] | None:
    """Capabilities the target advertises: --capability flags, else the
    emulator's config `capabilities`. None => no filtering (run everything)."""
    if args.capability:
        return set(args.capability)
    ecfg = cfg.get("emulator", {}).get(args.emulator, {})
    caps = ecfg.get("capabilities")
    return set(caps) if caps is not None else None


# --------------------------------------------------------------------------- #
# Building
# --------------------------------------------------------------------------- #


def build_probe(cfg: Config, name: str) -> tuple[bool, str]:
    suite_dir = Path(cfg["paths"]["suite_dir"])
    probe_dir = suite_dir / "probes" / name
    builder = probe_dir / "build.py"
    if builder.exists():
        # XDK-toolchain probe: the script drives the XDK's own CL/Link/imagebld.
        cmd = [sys.executable, str(builder)]
    else:
        # build_probe.py reads the toolchain paths from tools/config.toml and
        # runs make inside MSYS2 bash itself.
        script = suite_dir / "build_probe.py"
        cmd = [sys.executable, str(script), str(probe_dir), "-j4"]
    try:
        r = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            timeout=600,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
    except (OSError, subprocess.SubprocessError) as error:
        return False, f"Build failed: {error}"
    xbe = probe_dir / "bin" / "default.xbe"
    ok = r.returncode == 0 and xbe.exists()
    tail = (r.stdout + r.stderr).strip().splitlines()[-4:]
    return ok, "\n".join(tail)


# --------------------------------------------------------------------------- #
# Emulator adapters
# --------------------------------------------------------------------------- #


class RunResult:
    def __init__(
        self, trace_path: Path, log_path: Path, exit_code: int | None, timed_out: bool
    ) -> None:
        self.trace_path = trace_path
        self.log_path = log_path
        self.exit_code = exit_code
        self.timed_out = timed_out


def _clear_probe_output(path: Path) -> None:
    # A kill-on-close job may still be closing the guest's output handles
    # after its launcher has exited. Retry only Windows sharing violations.
    for attempt in range(21):
        try:
            path.unlink(missing_ok=True)
            return
        except PermissionError as exc:
            if getattr(exc, "winerror", None) != 32 or attempt == 20:
                raise
            time.sleep(0.05)


class CxbxAdapter:
    """Built-in adapter for the Cxbx emulator's headless --run/--log mode."""

    def __init__(self, cfg: Config) -> None:
        self.ecfg = cfg["emulator"]["cxbx"]
        self.suite_dir = Path(cfg["paths"]["suite_dir"])

    def run(
        self,
        name: str,
        timeout: int,
        extra_env: dict[str, str] | None = None,
        *,
        on_launch: Callable[[int, float], None] | None = None,
    ) -> RunResult:
        bindir = self.suite_dir / "probes" / name / "bin"
        xbe = bindir / "default.xbe"
        log = bindir / "run.log"
        _clear_probe_output(log)
        # D:\<name>.trace maps to the XBE directory for Cxbx.
        d_drive = (bindir / self.ecfg.get("d_drive", ".")).resolve()
        trace = d_drive / f"{name}.trace"
        _clear_probe_output(trace)

        args = [self.ecfg["exe"]]
        for a in self.ecfg["run_args"]:
            args.append(a.replace("{xbe}", str(xbe)).replace("{log}", str(log)))

        timed_out = False
        code = None
        env = dict(os.environ, **extra_env) if extra_env else None
        # The launcher owns the guest through a kill-on-close Windows job.
        # Only terminate this invocation's process handle, never an image name.
        p = subprocess.Popen(
            args,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            env=env,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:
            deadline = time.monotonic() + timeout
            if on_launch is not None:
                on_launch(p.pid, deadline)
            code = p.wait(timeout=max(0.0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            timed_out = True
        finally:
            if p.poll() is None:
                p.kill()
                p.wait(timeout=5)
        return RunResult(trace, log, code, timed_out)


class CustomAdapter:
    """Adapter for a third-party emulator via a command template.

    Placeholders: {xbe} {rundir} {log}. The emulator must write the probe's
    D:\\<name>.trace somewhere under {rundir}; we locate it by basename.
    """

    def __init__(self, cfg: Config, cmd_template: str) -> None:
        self.suite_dir = Path(cfg["paths"]["suite_dir"])
        self.cmd_template = cmd_template

    def run(self, name: str, timeout: int, extra_env: dict[str, str] | None = None) -> RunResult:
        bindir = self.suite_dir / "probes" / name / "bin"
        xbe = bindir / "default.xbe"
        rundir = bindir
        log = bindir / "run.log"
        trace = bindir / f"{name}.trace"
        if trace.exists():
            trace.unlink()
        cmd = self.cmd_template.format(xbe=str(xbe), rundir=str(rundir), log=str(log))
        timed_out = False
        code = None
        env = dict(os.environ, **extra_env) if extra_env else None
        # On Windows a command string with shell=False is passed straight to
        # CreateProcess; no cmd.exe parsing or metacharacter expansion happens.
        p = subprocess.Popen(cmd, shell=False, env=env)
        try:
            code = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            timed_out = True
            p.kill()
        # Find the trace anywhere under rundir (emulator chooses D: location).
        if not trace.exists():
            found = list(rundir.rglob(f"{name}.trace"))
            if found:
                trace = found[0]
        return RunResult(trace, log, code, timed_out)


def run_with_audio(
    adapter: CxbxAdapter | CustomAdapter,
    name: str,
    timeout: int,
    runtime_env: dict[str, str] | None,
    suite_dir: Path,
    keep_audio: bool = False,
    audio_source: str = "endpoint",
) -> tuple[RunResult, list[str]]:
    """One emulator run, recorded when the probe states what must be heard.

    The endpoint mix includes other applications. Retain the recording only
    when explicitly requested. Probes without tone tables run unrecorded.
    """
    try:
        tables = probe_audio_tones(suite_dir, name)
        expectations = parse_tone_expectations(tables)
    except (OSError, TypeError, ValueError) as error:
        return adapter.run(name, timeout, runtime_env), [f"AUDIO config FAIL: {error}"]
    if not tables:
        return adapter.run(name, timeout, runtime_env), []
    recorder: Recorder | ProcessRecorder | None = None
    lines: list[str] = []
    if audio_source == "endpoint":
        # Open the shared endpoint before the guest can start playing.
        try:
            recorder = Recorder()
            recorder.start()
        except AudioCaptureError as error:
            return adapter.run(name, timeout, runtime_env), [f"AUDIO capture FAIL: {error}"]

    try:
        if audio_source == "process" and isinstance(adapter, CxbxAdapter):
            helper = Path(adapter.ecfg["build_dir"]) / "tests/host/process_loopback.exe"

            def attach(parent: int, deadline: float) -> None:
                nonlocal recorder
                guest = child_guest_pid(parent, timeout=min(timeout, 5))
                if guest is None:
                    lines.append("AUDIO capture FAIL: guest process not found")
                    return
                try:
                    capture = ProcessRecorder(helper, guest)
                    capture.start(timeout=max(0.01, min(10.0, deadline - time.monotonic())))
                    recorder = capture
                except AudioCaptureError as error:
                    lines.append(f"AUDIO capture FAIL: {error}")

            result = adapter.run(name, timeout, runtime_env, on_launch=attach)
        else:
            result = adapter.run(name, timeout, runtime_env)
    finally:
        if recorder is not None:
            try:
                recording = recorder.stop()
            except AudioCaptureError as error:
                lines.append(f"AUDIO capture FAIL: {error}")
    if recorder is None or lines:
        return result, lines or ["AUDIO capture FAIL: guest capture did not start"]
    if keep_audio:
        try:
            recording.write_wav(suite_dir / "probes" / name / "bin" / "audio.wav")
        except OSError as error:
            print(f"Could not retain audio for {name}: {error}", file=sys.stderr)
    try:
        lines = check_audio_tones(recording, expectations)
    except (TypeError, ValueError) as error:
        lines = [f"AUDIO check FAIL: {error}"]
    return result, lines


# --------------------------------------------------------------------------- #
# Trace parsing, normalization, golden diff
# --------------------------------------------------------------------------- #


class ProbeResult:
    def __init__(self, name: str) -> None:
        self.name = name
        self.verdict = "NOTRACE"  # PASS | FAIL | NOTRACE | TIMEOUT
        self.checks = 0
        self.fails = 0
        self.fail_names: list[str] = []
        self.fail_lines: list[str] = []  # full failing CHK lines (with expect=/got=)
        self.golden = "-"  # OK | DIFF | NEW | -
        self.diff = ""
        self.trace_text = ""
        self.timed_out = False
        self.exit_code: int | None = None
        self.process_error = ""
        self.host_trace_text = ""
        self.host_trace_error = ""
        self.image_lines: list[str] = []  # per-artifact image-golden outcomes
        self.image_fail = False
        self.audio_lines: list[str] = []  # [[audio_tone]] outcomes against the loopback
        self.audio_fail = False

    def passed(self) -> bool:
        return (
            self.verdict == "PASS"
            and not self.process_error
            and self.fails == 0
            and not self.fail_names
            and self.golden != "DIFF"
            and not self.host_trace_error
            and not self.image_fail
            and not self.audio_fail
        )


CHK_RE = re.compile(r"^CHK (\S+) .*?(PASS|FAIL)\s*$")
RESULT_RE = re.compile(r"^#result (\S+) verdict=(\S+) checks=(\d+) fail=(\d+)")


def dbgprint_trace(log_path: Path | None) -> str:
    """Reconstruct the probe trace from the DbgPrint mirror in the emulator log.

    The probe writes its trace to two channels for redundancy: the guest
    D:\\<probe>.trace file and a live DbgPrint mirror the emulator captures into
    its log. The file channel goes through the guest's FATX / D:\\ remap and can
    hiccup under host load (automount race, transient open/lock failure, a
    truncated write); the DbgPrint mirror is delivered synchronously by the
    emulator itself and is far more reliable. Used only as a fallback, so a
    file-channel flake can't turn a passing probe into a spurious
    NOTRACE/PARTIAL/TIMEOUT. Emulators that don't capture DbgPrint just yield ""
    here and lose nothing."""
    if not log_path:
        return ""
    try:
        # A timed-out probe may have emitted a large volume of diagnostics.
        # Keep only trace payloads while reading the log one line at a time.
        with Path(log_path).open(encoding="utf-8", errors="replace") as log:
            return "\n".join(
                payload
                for line in log
                if (payload := extract_prefixed_payload(line.rstrip("\r\n"), "XT")) is not None
            )
    except OSError:
        return ""


def parse_trace(text: str, res: ProbeResult) -> None:
    for line in text.splitlines():
        # XDK mirrors use two spaces after CHK. Keep existing golden
        # projections stable while reporting failures from either harness.
        m = CHK_RE.match(line.replace("CHK  ", "CHK ", 1))
        if m and m.group(2) == "FAIL":
            res.fail_names.append(m.group(1))
            res.fail_lines.append(line.strip())
        r = RESULT_RE.match(line)
        if r:
            res.verdict = r.group(2)
            res.checks = int(r.group(3))
            res.fails = int(r.group(4))
    if res.verdict == "NOTRACE" and text.strip():
        # Trace exists but no #result line -> probe crashed mid-run.
        res.verdict = "PARTIAL"


def normalize_for_golden(text: str, keep_values: bool = False) -> list[str]:
    """Stable, value-independent projection used for regression diffing:
    keep header, CHK verdicts (name+verdict only), and the #result line."""
    out = []
    for line in text.splitlines():
        if line.startswith("#suite") or line.startswith("#probe"):
            out.append(line)
        elif line.startswith("CHK "):
            m = CHK_RE.match(line)
            if m:
                out.append(line.strip() if keep_values else f"CHK {m.group(1)} {m.group(2)}")
        elif line.startswith("#result"):
            out.append(line)
    return out


def capture_host_trace(event_path: Path, probe: str) -> tuple[str, str]:
    """Decode a requested Cxbx event stream into a stable per-probe host trace."""
    if not event_path.exists():
        return "", "requested event file was not created"
    try:
        decoded = decode_event_file(event_path)
    except (OSError, ValueError) as error:
        return "", str(error)
    lines: list[str] = []
    for record in decoded["records"]:
        if record["kind"] == "event":
            lines.append(str(record["text"]))
        elif record["kind"] == "dropped":
            lines.append(
                f"TRACE| v=2 dropped tid_ix={record['thread_index']} count={record['count']}"
            )
        else:
            return "", f"unknown event id {record['event_id']}"
    output = OUT_DIR / f"{probe}.host.trace"
    output.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf-8", newline="\n")
    violations = decoded["sequence_violations"]
    return "\n".join(lines), "; ".join(str(item) for item in violations)


def golden_compare(
    suite_dir: Path, emulator: str, res: ProbeResult, update: bool, keep_values: bool
) -> None:
    # Goldens are per-emulator baselines (golden/<emulator>/<probe>.golden), so
    # each target tracks its own progress without clobbering another's.
    gdir = suite_dir / "golden" / emulator
    gpath = gdir / f"{res.name}.golden"
    actual = normalize_for_golden(res.trace_text, keep_values)
    if update:
        gdir.mkdir(parents=True, exist_ok=True)
        # Line feeds, as the repository's .gitattributes has every text file.
        gpath.write_text("\n".join(actual) + "\n", encoding="utf-8", newline="\n")
        res.golden = "WROTE"
        return
    if not gpath.exists():
        res.golden = "NEW"
        return
    golden = gpath.read_text(encoding="utf-8").splitlines()
    if golden == actual:
        res.golden = "OK"
    else:
        res.golden = "DIFF"
        res.diff = "\n".join(
            difflib.unified_diff(
                golden,
                actual,
                fromfile=f"{res.name}.golden",
                tofile=f"{res.name}.actual",
                lineterm="",
            )
        )


# --------------------------------------------------------------------------- #
# Image goldens (pixel regression on emulator-dumped BMPs)
# --------------------------------------------------------------------------- #


def read_bmp_pixels(path: Path) -> tuple[int, int, bytearray]:
    """Minimal reader for the emulator's own dumps: uncompressed 24/32-bit BMP,
    top-down or bottom-up. Returns (width, height, BGR triples, row 0 = top)."""
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError(f"{path.name}: not a BMP")
    offset = int.from_bytes(data[10:14], "little")
    width = int.from_bytes(data[18:22], "little", signed=True)
    height = int.from_bytes(data[22:26], "little", signed=True)
    bpp = int.from_bytes(data[28:30], "little")
    compression = int.from_bytes(data[30:34], "little")
    if compression != 0 or bpp not in (24, 32) or width <= 0 or height == 0:
        raise ValueError(f"{path.name}: unsupported BMP (bpp={bpp} comp={compression})")
    top_down = height < 0
    height = abs(height)
    step = bpp // 8
    stride = (width * step + 3) & ~3
    if len(data) < offset + stride * height:
        raise ValueError(f"{path.name}: truncated BMP")
    pixels = bytearray(width * height * 3)
    for y in range(height):
        source_y = y if top_down else height - 1 - y
        row = data[offset + source_y * stride : offset + source_y * stride + width * step]
        for x in range(width):
            i = (y * width + x) * 3
            pixels[i : i + 3] = row[x * step : x * step + 3]
    return width, height, pixels


def compare_bmp_images(
    actual: Path, golden: Path, max_channel_delta: int, max_diff_fraction: float
) -> tuple[bool, str]:
    """Pixel-compare two BMPs on the BGR channels (alpha is dump-dependent).
    Exact byte equality short-circuits; otherwise pixels whose worst channel
    delta exceeds max_channel_delta count as differing, and the differing
    fraction must stay within max_diff_fraction."""
    actual_w, actual_h, actual_px = read_bmp_pixels(actual)
    golden_w, golden_h, golden_px = read_bmp_pixels(golden)
    if (actual_w, actual_h) != (golden_w, golden_h):
        return False, f"size {actual_w}x{actual_h} != golden {golden_w}x{golden_h}"
    if actual_px == golden_px:
        return True, "identical"
    differing = 0
    worst = 0
    for i in range(0, len(actual_px), 3):
        delta = max(
            abs(actual_px[i] - golden_px[i]),
            abs(actual_px[i + 1] - golden_px[i + 1]),
            abs(actual_px[i + 2] - golden_px[i + 2]),
        )
        if delta > worst:
            worst = delta
        if delta > max_channel_delta:
            differing += 1
    fraction = differing / (actual_w * actual_h)
    ok = fraction <= max_diff_fraction
    return ok, (
        f"{differing}/{actual_w * actual_h} pixels differ "
        f"(fraction={fraction:.4f}, worst_delta={worst}; "
        f"tolerance delta<={max_channel_delta} fraction<={max_diff_fraction})"
    )


def golden_images_compare(
    suite_dir: Path, emulator: str, res: ProbeResult, update: bool, temp: Path
) -> None:
    entries = probe_golden_images(suite_dir, res.name)
    if not entries:
        return
    golden_dir = suite_dir / "golden" / emulator / "images" / res.name
    for entry in entries:
        artifact = temp / entry["artifact"]
        golden_path = golden_dir / entry["artifact"]
        if not artifact.exists():
            res.image_fail = True
            res.image_lines.append(f"{entry['artifact']}: MISSING (no dump was written)")
            continue
        if update:
            golden_dir.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(artifact, golden_path)
            res.image_lines.append(f"{entry['artifact']}: WROTE golden")
            continue
        if not golden_path.exists():
            res.image_lines.append(f"{entry['artifact']}: NEW (no golden; use --update-golden)")
            continue
        try:
            ok, detail = compare_bmp_images(
                artifact,
                golden_path,
                entry["max_channel_delta"],
                entry["max_diff_fraction"],
            )
        except ValueError as error:
            ok, detail = False, str(error)
        if ok:
            res.image_lines.append(f"{entry['artifact']}: OK ({detail})")
        else:
            res.image_fail = True
            res.image_lines.append(f"{entry['artifact']}: DIFF ({detail})")


# --------------------------------------------------------------------------- #
# Reporting
# --------------------------------------------------------------------------- #


def print_report(results: Sequence[ProbeResult], emulator: str) -> bool:
    print()
    width = max((len(result.name) + 2 for result in results), default=14)
    width = max(width, 14)
    print(f"  Xbox conformance suite -- target: {emulator}")
    print("  " + "-" * 62)
    print(f"  {'PROBE':<{width}}{'VERDICT':<10}{'CHECKS':<8}{'FAIL':<6}{'GOLDEN':<8}")
    print("  " + "-" * 62)
    n_pass = n_fail = 0
    for r in results:
        mark = {
            "PASS": "PASS",
            "FAIL": "FAIL",
            "NOTRACE": "NO-TRACE",
            "PARTIAL": "PARTIAL",
            "TIMEOUT": "TIMEOUT",
        }.get(r.verdict, r.verdict)
        if r.passed():
            n_pass += 1
        else:
            n_fail += 1
            if mark == "PASS":
                mark = "FAIL"
        print(f"  {r.name:<{width}}{mark:<10}{r.checks:<8}{r.fails:<6}{r.golden:<8}")
    print("  " + "-" * 62)
    print(f"  {n_pass} passed, {n_fail} not-passed, {len(results)} total")

    for r in results:
        if r.process_error:
            print(f"  [{r.name}] {r.process_error}")
        if r.fail_lines:
            # Show the full failing checks (with expect=/got=) so a divergence is
            # actionable without opening the .trace file.
            print(f"\n  [{r.name}] failed checks:")
            for line in r.fail_lines:
                print("    " + line)
        elif r.fail_names:
            print(f"\n  [{r.name}] failed checks: {', '.join(r.fail_names)}")
        if r.diff:
            print(f"\n  [{r.name}] golden diff:")
            for line in r.diff.splitlines():
                print("    " + line)
        if r.image_lines:
            print(f"\n  [{r.name}] image goldens:")
            for line in r.image_lines:
                print("    " + line)
        if r.audio_lines:
            print(f"\n  [{r.name}] audio:")
            for line in r.audio_lines:
                print("    " + line)
        if r.host_trace_error:
            print(f"\n  [{r.name}] host trace error: {r.host_trace_error}")
    print()
    return n_fail == 0


def write_junit(results: Sequence[ProbeResult], emulator: str) -> None:
    OUT_DIR.mkdir(exist_ok=True)
    ts = ET.Element(
        "testsuite",
        name=f"xbox-conformance:{emulator}",
        tests=str(len(results)),
        failures=str(sum(1 for r in results if not r.passed())),
    )
    for r in results:
        tc = ET.SubElement(
            ts,
            "testcase",
            classname=emulator,
            name=r.name,
            assertions=str(r.checks),
        )
        if not r.passed():
            msg = f"verdict={r.verdict} fails={r.fails}"
            if r.process_error:
                msg += "; " + r.process_error
            if r.fail_names:
                msg += " (" + ", ".join(r.fail_names) + ")"
            if r.golden == "DIFF":
                msg += "; trace golden mismatch"
            if r.host_trace_error:
                msg += "; " + r.host_trace_error
            if r.image_fail:
                msg += "; image golden mismatch"
            if r.audio_fail:
                msg += "; audio mismatch"
            fail = ET.SubElement(
                tc, "failure", message=msg, type=r.verdict if r.verdict != "PASS" else "regression"
            )
            fail.text = (
                "\n".join(r.image_lines + r.audio_lines) + "\n" + (r.diff or r.trace_text)[:4000]
            )
    path = OUT_DIR / "results.xml"
    ET.ElementTree(ts).write(path, encoding="utf-8", xml_declaration=True)
    print(f"  JUnit: {path}")


# --------------------------------------------------------------------------- #
# Commands
# --------------------------------------------------------------------------- #


def cmd_list(cfg: Config, _args: argparse.Namespace) -> int:
    suite_dir = Path(cfg["paths"]["suite_dir"])
    for name in discover_probes(suite_dir):
        print(name)
    return 0


def cmd_build(cfg: Config, args: argparse.Namespace) -> int:
    suite_dir = Path(cfg["paths"]["suite_dir"])
    names = args.probe or discover_probes(suite_dir)
    rc = 0
    for name in names:
        print(f"[build] {name} ...", end=" ", flush=True)
        ok, tail = build_probe(cfg, name)
        print("OK" if ok else "FAILED")
        if not ok:
            rc = 1
            print("    " + tail.replace("\n", "\n    "))
    return rc


def make_adapter(cfg: Config, args: argparse.Namespace) -> CxbxAdapter | CustomAdapter:
    if args.emulator == "cxbx":
        return CxbxAdapter(cfg)
    if args.emulator == "custom":
        if not args.cmd:
            sys.exit('--emulator custom requires --cmd "...{xbe}..."')
        return CustomAdapter(cfg, args.cmd)
    sys.exit(f"unknown emulator: {args.emulator}")


def cmd_run(cfg: Config, args: argparse.Namespace) -> int:
    suite_dir = Path(cfg["paths"]["suite_dir"])
    explicit = bool(args.probe)
    names = args.probe or discover_probes(suite_dir)
    adapter = make_adapter(cfg, args)
    timeout = args.timeout or cfg["emulator"].get("cxbx", {}).get("timeout", 25)
    audio_source = getattr(args, "audio_source", "endpoint")
    if audio_source == "process" and (
        not isinstance(adapter, CxbxAdapter) or not adapter.ecfg.get("build_dir")
    ):
        print("--audio-source process requires the cxbx adapter and build_dir", file=sys.stderr)
        return 2
    if args.host_channel and args.emulator != "cxbx":
        print("--host-channel currently requires the cxbx adapter", file=sys.stderr)
        return 2

    # Capability filtering: skip probes whose required tags the target does not
    # advertise (e.g. an "nv2a" probe on an emulator with no GPU model, which
    # would hang on an untrapped 0xFD... access). Explicitly named probes and
    # --all bypass the filter.
    skipped: list[tuple[str, list[str]]] = []
    caps = target_capabilities(cfg, args)
    if not explicit and not args.all and caps is not None:
        kept = []
        for n in names:
            missing = [t for t in probe_tags(suite_dir, n) if t not in caps]
            if missing:
                skipped.append((n, missing))
            else:
                kept.append(n)
        names = kept

    if not args.no_build:
        if cmd_build(cfg, argparse.Namespace(probe=names)) != 0:
            print("build failed; aborting run")
            return 1

    results = []
    for name in names:
        print(f"[run] {name} ...", end=" ", flush=True)
        # Retry an incomplete trace once with a fresh artifact directory.
        event_path: Path | None = None
        for attempt in range(2):
            with launch_directory("cxbx-probe-") as temp:
                runtime_env = probe_env(suite_dir, name)
                runtime_env.update(TEMP=str(temp), TMP=str(temp))
                if args.host_channel:
                    OUT_DIR.mkdir(exist_ok=True)
                    event_path = OUT_DIR / f"{name}.evt"
                    event_path.unlink(missing_ok=True)
                    channels = {
                        item.strip()
                        for item in runtime_env.get("CXBX_TRACE", "").split(",")
                        if item.strip()
                    }
                    channels.update(args.host_channel)
                    runtime_env["CXBX_TRACE"] = ",".join(sorted(channels))
                    runtime_env["CXBX_TRACE_EVT_FILE"] = str(event_path.resolve())
                rr, audio_lines = run_with_audio(
                    adapter,
                    name,
                    timeout,
                    runtime_env,
                    suite_dir,
                    getattr(args, "keep_audio", False),
                    audio_source,
                )
                res = ProbeResult(name)
                if rr.trace_path and Path(rr.trace_path).exists():
                    res.trace_text = Path(rr.trace_path).read_text(
                        encoding="utf-8", errors="replace"
                    )
                    parse_trace(res.trace_text, res)
                elif rr.timed_out:
                    res.verdict = "TIMEOUT"
                # Fall back to the DbgPrint mirror in the emulator log when the
                # guest's file-channel trace is missing or truncated: it is the same
                # trace delivered through the emulator's own synchronous logging, so
                # it survives a D:\ file-I/O flake under load. Only adopt it when it
                # carries a complete #result -- a mirror that is itself partial adds
                # nothing and we let the retry/timeout path handle it.
                if res.verdict in ("NOTRACE", "PARTIAL", "TIMEOUT"):
                    mirror = dbgprint_trace(rr.log_path)
                    if mirror.strip():
                        mres = ProbeResult(name)
                        parse_trace(mirror, mres)
                        if mres.verdict not in ("NOTRACE", "PARTIAL"):
                            mres.trace_text = mirror
                            res = mres
                # A complete trace can precede a crash or a hung shutdown.
                # Apply the adapter contract after selecting either trace channel.
                res.timed_out = rr.timed_out
                res.exit_code = rr.exit_code
                if args.emulator == "cxbx":
                    if rr.timed_out:
                        res.process_error = "launcher timeout"
                    elif rr.exit_code != 0:
                        res.process_error = f"launcher exit code {rr.exit_code}"
                retry = (
                    attempt == 0
                    and not res.process_error
                    and res.verdict in ("TIMEOUT", "NOTRACE", "PARTIAL")
                )
                if not retry:
                    update = args.update_golden and not res.process_error
                    golden_images_compare(suite_dir, args.emulator, res, update, temp)
            if not retry:
                break
            print(f"{res.verdict}, retrying ...", end=" ", flush=True)
        if event_path is not None:
            res.host_trace_text, res.host_trace_error = capture_host_trace(event_path, name)
        if res.trace_text:
            keep_values = args.golden_values or probe_golden_mode(suite_dir, name) == "values"
            golden_compare(suite_dir, args.emulator, res, update, keep_values)
        res.audio_lines = audio_lines
        res.audio_fail = audio_failed(audio_lines) > 0
        status = "FAIL" if res.verdict == "PASS" and not res.passed() else res.verdict
        if res.golden != "-":
            status += f" ({res.golden})"
        if res.image_fail:
            status += " IMGDIFF"
        if res.audio_fail:
            status += " AUDIO"
        print(status)
        results.append(res)

    ok = print_report(results, args.emulator)
    for n, miss in skipped:
        print(f"  skipped {n} (target lacks capability: {', '.join(miss)})")

    if getattr(args, "show_trace", False):
        for r in results:
            print(f"\n  === trace: {r.name} ===")
            for line in r.trace_text.splitlines():
                print("    " + line)
    if getattr(args, "show_host_trace", False):
        for result in results:
            print(f"\n  === host trace: {result.name} ===")
            for line in result.host_trace_text.splitlines():
                print("    " + line)

    write_junit(results, args.emulator)
    return 0 if ok else 1


def cmd_gate(cfg: Config, args: argparse.Namespace) -> int:
    """One-command CI gate: audit the kernel thunk table, (re)build the emulator,
    build every probe, run the full suite. Exit 0 only if the audit passes and
    every probe passes and matches its golden."""
    generator = repo_root() / "tools" / "trace" / "gen_trace.py"
    print("[gate] checking generated trace contracts ...", flush=True)
    generated = subprocess.run(
        [sys.executable, str(generator), "--check", "--self-test"],
        capture_output=True,
        text=True,
    )
    if generated.returncode != 0:
        sys.stdout.write(generated.stdout)
        sys.stderr.write(generated.stderr)
        print("[gate] generated trace contract FAILED")
        return 1

    event_decoder = repo_root() / "tools" / "traceevt.py"
    decoded = subprocess.run(
        [sys.executable, str(event_decoder), "--self-test"],
        capture_output=True,
        text=True,
    )
    if decoded.returncode != 0:
        sys.stdout.write(decoded.stdout)
        sys.stderr.write(decoded.stderr)
        print("[gate] binary trace decoder FAILED")
        return 1

    # Fail-fast source check: the kernel thunk table must match the Xbox ABI
    # ordinals (a shift there crashes every title at startup with no obvious cause).
    audit = Path(__file__).resolve().parents[1] / "kernelaudit" / "check_kernel_thunks.py"
    if audit.exists():
        print("[gate] auditing kernel thunk ordinals ...", flush=True)
        r = subprocess.run([sys.executable, str(audit)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode != 0:
            sys.stdout.write(r.stderr)
            print("[gate] kernel-thunk audit FAILED")
            return 1

    ecfg = cfg["emulator"].get(args.emulator, {})
    build_dir = ecfg.get("build_dir")
    if build_dir:
        if not (Path(build_dir) / "build.ninja").exists():
            print(f"[gate] configuring emulator build ({build_dir}) ...", flush=True)
            r = subprocess.run(
                [
                    "meson",
                    "setup",
                    build_dir,
                    "--cross-file",
                    str(repo_root() / "cross/i686-windows-clang.ini"),
                ],
                capture_output=True,
                text=True,
            )
            if r.returncode != 0:
                print((r.stdout + r.stderr)[-2000:])
                print("[gate] emulator configure FAILED")
                return 1
        print(f"[gate] building emulator ({build_dir}) ...", flush=True)
        r = subprocess.run(["ninja", "-C", build_dir], capture_output=True, text=True)
        if r.returncode != 0:
            print((r.stdout + r.stderr)[-2000:])
            print("[gate] emulator build FAILED")
            return 1
        print("[gate] emulator build OK")

    run_args = argparse.Namespace(
        emulator=args.emulator,
        cmd=args.cmd,
        probe=None,
        timeout=args.timeout,
        audio_source=args.audio_source,
        no_build=False,
        capability=None,
        all=True,
        update_golden=False,
        golden_values=False,
        show_trace=False,
        host_channel=[],
        show_host_trace=False,
    )
    return cmd_run(cfg, run_args)


def add_audio_source(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--audio-source",
        choices=("endpoint", "process"),
        default="endpoint",
        help="capture the default output mix or only the launched Cxbx guest",
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="Xbox conformance suite runner")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_list = sub.add_parser("list", help="list discovered probes")
    p_list.set_defaults(func=cmd_list)

    b = sub.add_parser("build", help="build probe XBEs")
    b.add_argument("probe", nargs="*", help="probe names (default: all)")
    b.set_defaults(func=cmd_build)

    r = sub.add_parser("run", help="build+run probes against an emulator")
    r.add_argument("--emulator", default="cxbx", help="cxbx | custom")
    r.add_argument("--cmd", help="custom emulator command template")
    r.add_argument("--probe", action="append", help="probe name (repeatable)")
    r.add_argument("--timeout", type=int, help="per-probe timeout seconds")
    r.add_argument("--no-build", action="store_true", help="skip building")
    r.add_argument(
        "--capability",
        action="append",
        help="declare a target capability, e.g. nv2a (repeatable); overrides config",
    )
    r.add_argument("--all", action="store_true", help="run all probes, ignore capability filter")
    r.add_argument(
        "--update-golden", action="store_true", help="write current normalized traces as goldens"
    )
    r.add_argument(
        "--golden-values",
        action="store_true",
        help="preserve complete CHK expect/got values in golden comparisons",
    )
    r.add_argument(
        "--show-trace", action="store_true", help="print each probe's full trace after the report"
    )
    r.add_argument(
        "--host-channel",
        action="append",
        default=[],
        help="capture and decode a Cxbx host trace channel (repeatable)",
    )
    r.add_argument(
        "--show-host-trace",
        action="store_true",
        help="print decoded host-channel captures after the report",
    )
    add_audio_source(r)
    r.add_argument(
        "--keep-audio",
        action="store_true",
        help="retain the selected audio source as a WAV for tone probes",
    )
    r.set_defaults(func=cmd_run)

    g = sub.add_parser("gate", help="CI gate: build emulator + every probe, run the full suite")
    g.add_argument("--emulator", default="cxbx", help="cxbx | custom")
    g.add_argument("--cmd", help="custom emulator command template")
    g.add_argument("--timeout", type=int, help="per-probe timeout seconds")
    add_audio_source(g)
    g.set_defaults(func=cmd_gate)

    args = ap.parse_args()
    cfg = load_config()
    func = cast(CommandFunc, args.func)
    return func(cfg, args)


if __name__ == "__main__":
    sys.exit(main() or 0)
