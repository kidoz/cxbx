"""Benchmark the native raster probe and Vulkan renderer. See docs/how-to/compare-title-runs.md."""

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SUITE = ROOT / "tests/suite"
FLAGS = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
ENV = {
    "CXBX_NV2A_RASTER": "1",
    "CXBX_NV2A_RASTER_LOG": "0",
    "CXBX_NV2A_RASTER_WORKERS": "3",
    "CXBX_TEST_VULKAN": "1",
    "CXBX_VK_PROFILE": "1",
}


def build_probe(work: Path) -> Path:
    # Build a separate copy. Never replace the conformance probe's objects or XBE.
    probe = work / "probes/nv2a_raster"
    probe.mkdir(parents=True)
    common = work / "common"
    common.mkdir()
    for path in (SUITE / "common").iterdir():
        if path.suffix in {".c", ".h", ".mk"}:
            shutil.copyfile(path, common / path.name)
    shutil.copyfile(SUITE / "probes/nv2a_raster/main.c", probe / "main.c")
    (probe / "Makefile").write_text(
        "XBE_TITLE = raster_bench\nCFLAGS += -DCXBX_RASTER_BENCH\ninclude ../../common/probe.mk\n",
        encoding="utf-8",
    )
    subprocess.run(
        [sys.executable, SUITE / "build_probe.py", probe, "-j4"],
        check=True,
        timeout=300,
        creationflags=FLAGS,
        stdout=sys.stderr,
    )
    return probe / "bin/default.xbe"


def samples(log: str, gpu: str) -> dict[str, float]:
    if not re.search(r"#result nv2a_raster verdict=PASS checks=\d+ fail=0", log):
        raise ValueError("Missing or failed raster checks")
    results = {}
    for case in ("triangle", "clip"):
        match = re.search(rf"raster_bench {case} ticks=(\d+) frequency=(\d+) draws=(\d+)", log)
        if not match:
            raise ValueError(f"No {case} sample")
        ticks, frequency, draws = map(int, match.groups())
        if min(ticks, frequency) <= 0 or draws != 96:
            raise ValueError(f"Invalid {case} measurement")
        results[f"{case}_us_per_draw"] = ticks * 1e6 / frequency / draws
    frames: dict[int, dict[str, int]] = {}
    for line in gpu.splitlines():
        if line.startswith(("VULKAN| profile v=1 ", "VKTEXCOST| v=1 ")):
            fields = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)}
            frames.setdefault(fields["frame"], {}).update(fields)
    # Discard initialization and swapchain creation. Check the workload, not
    # a machine-dependent time threshold.
    measured = [frames[i] for i in range(5, 35)]
    expected = {"hits": 63, "changed": 1, "uploads": 1, "bytes": 65536, "draws": 64, "submits": 1}
    if any(row.get(k) != v for row in measured for k, v in expected.items()):
        raise ValueError("Unexpected texture or submission counts")
    if any(row["gpu"] < 0 for row in measured):
        raise ValueError("GPU timestamp queries are unavailable or incomplete")
    for key in ("texture", "draw", "wait", "copy", "wall", "gpu", "present", "acquire"):
        results[f"frame_{key}_us"] = statistics.median(row[key] for row in measured)
    return results


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    comparison = parser.add_mutually_exclusive_group()
    comparison.add_argument(
        "--baseline", type=Path, help="Directory holding matching EXE, DLL and renderer test"
    )
    comparison.add_argument(
        "--compare-mailbox", action="store_true", help="Pair FIFO and mailbox on the same build"
    )
    parser.add_argument("--runs", type=int, default=5)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    build = args.build.resolve()
    work = Path(tempfile.mkdtemp(prefix="render-bench-", dir=build))
    print(f"Artifacts in {work}", file=sys.stderr)
    probe = build_probe(work)
    variants = {"current": (build / "src/cxbx", build / "tests/host")}
    if args.compare_mailbox:
        current = variants["current"]
        variants = {"fifo": current, "mailbox": current}
    if args.baseline:
        base = args.baseline.resolve()
        variants["baseline"] = (base, base)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("CXBX_", "VK_"))}
    env.update(ENV)
    overrides = {
        name: {"CXBX_VK_MAILBOX": str(int(name == "mailbox"))} if args.compare_mailbox else {}
        for name in variants
    }
    data: dict[str, list[dict[str, float]]] = {name: [] for name in variants}
    hashes = {}
    adapters = set()
    for index in range(args.runs):
        order = list(variants)
        if index % 2:
            order.reverse()
        for name in order:
            native, host = variants[name]
            env.update(overrides[name])
            exe, renderer = native / "cxbx.exe", host / "host_vulkan_renderer_test.exe"
            folder = work / f"{index}-{name}"
            folder.mkdir()
            env["CXBX_CONFIG_DIR"] = str(folder / "config")
            log = folder / "native.log"
            for path in (exe, native / "Cxbx.dll", renderer, probe):
                hashes[str(path)] = hashlib.sha256(path.read_bytes()).hexdigest()
            with (folder / "gpu.log").open("wb") as stream:
                subprocess.run(
                    [renderer, "texture_benchmark"],
                    cwd=folder,
                    env=env,
                    stdout=stream,
                    stderr=subprocess.STDOUT,
                    check=True,
                    timeout=45,
                    creationflags=FLAGS,
                )
            subprocess.run(
                [exe, "--run", probe, "--log", log],
                cwd=folder,
                env=env,
                check=True,
                timeout=45,
                creationflags=FLAGS,
            )
            gpu = (folder / "gpu.log").read_text(errors="replace")
            if args.compare_mailbox:
                ready = [line for line in gpu.splitlines() if "VULKAN| device ready:" in line]
                if not ready or any(f"present={name}" not in line for line in ready):
                    raise ValueError(
                        f"Could not verify {name} presentation in {folder / 'gpu.log'}"
                    )
            adapters.add(next(line for line in gpu.splitlines() if "VULKAN| adapter:" in line))
            data[name].append(samples(log.read_text(errors="replace"), gpu))
    if len(adapters) != 1:
        raise ValueError("Runs used different adapters")
    summary: dict[str, dict[str, list[float]]] = {}
    for name, rows in data.items():
        summary[name] = {}
        for key in rows[0]:
            values = [row[key] for row in rows]
            summary[name][key] = [
                round(n, 3) for n in (min(values), statistics.median(values), max(values))
            ]
    report = {
        "platform": platform.platform(),
        "cpu": platform.processor(),
        "environment": ENV,
        "overrides": overrides,
        "adapter": adapters.pop(),
        "sha256": hashes,
        "runs": data,
        "min_median_max": summary,
    }
    (work / "results.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
