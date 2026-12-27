# SPDX-License-Identifier: MIT
"""Compare already-built XBEs against Cxbx text and framebuffer goldens on the portable runner."""

from __future__ import annotations

import argparse
import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from xtest import (
    ProbeResult,
    compare_bmp_images,
    golden_compare,
    parse_trace,
    probe_env,
    probe_golden_images,
    probe_golden_mode,
)

SUITE = Path(__file__).resolve().parents[2] / "tests" / "suite"


def compare(runner: Path, image: Path) -> str:
    name = image.parents[1].name
    with tempfile.TemporaryDirectory(prefix="cxbx probe ") as data:
        command: list[str | Path] = [runner, image, "--data", data, "--overlay"]
        frames = probe_golden_images(SUITE, name)
        if len(frames) > 1:
            return "multiple frame captures unsupported"
        capture = Path(data) / "scanout.bmp"
        if frames:
            command.extend(["--capture", capture])
        try:
            run = subprocess.run(
                command,
                env={**os.environ, **probe_env(SUITE, name)},
                capture_output=True,
                timeout=12,
                check=False,
            )
        except subprocess.TimeoutExpired:
            return "timeout"
        if run.returncode:
            return (
                " ".join(run.stderr.decode(errors="replace").strip().splitlines()[-2:])
                or f"exit {run.returncode}"
            )
        path = Path(data) / "D" / f"{name}.trace"
        if not path.is_file():
            return "missing trace"
        trace = path.read_bytes()
        debug = [line[4:] for line in run.stdout.splitlines() if line.startswith(b"XT| ")]
        if not debug or debug[-1] != b"#end" or trace.splitlines() != debug:
            return "incomplete or inconsistent file and DbgPrint traces"
        result = ProbeResult(name)
        result.trace_text = trace.decode("utf-8", errors="replace")
        parse_trace(result.trace_text, result)
        if result.verdict != "PASS" or result.fails or result.fail_names:
            return f"{result.verdict} {result.fail_names}"
        golden_compare(SUITE, "cxbx", result, False, probe_golden_mode(SUITE, name) == "values")
        if result.golden == "NEW":
            return "passed without a text golden"
        if result.golden != "OK":
            return result.diff or "text golden mismatch"
        if frames:
            frame = frames[0]
            reference = SUITE / "golden" / "cxbx" / "images" / name / frame["artifact"]
            if not capture.is_file() or not reference.is_file():
                return "missing scanout capture or golden"
            try:
                ok, reason = compare_bmp_images(
                    capture, reference, frame["max_channel_delta"], frame["max_diff_fraction"]
                )
            except (OSError, ValueError) as error:
                return f"invalid scanout bitmap {error}"
            if not ok:
                return f"scanout mismatch {reason}"
        return ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runner", type=Path)
    parser.add_argument("--jobs", type=int, default=1, help="parallel guest processes")
    parser.add_argument("probes", nargs="*", help="probe names (default: all built probes)")
    args = parser.parse_args()
    images = {p.parents[1].name: p for p in (SUITE / "probes").glob("*/bin/default.xbe")}
    selection = args.probes or sorted(images)
    if not selection or not args.runner.is_file():
        parser.error("build the runner and probes first")
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    runner = args.runner.resolve()

    def run_probe(name: str) -> str:
        return compare(runner, images[name]) if name in images else "missing XBE"

    failed = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for name, reason in zip(selection, pool.map(run_probe, selection), strict=True):
            if reason:
                failed += 1
            print(name, reason or "PASS", flush=True)
    print(f"{len(selection) - failed}/{len(selection)} matching goldens")
    return int(failed != 0)


if __name__ == "__main__":
    raise SystemExit(main())
