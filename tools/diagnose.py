#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Diagnose a saved title run, or capture an explicit XBE with the bounded title runner."""

import argparse
import contextlib
import json
import re
import sys
import tempfile
from collections import Counter, deque
from collections.abc import Iterator
from pathlib import Path
from typing import Any

import analyze_hang
import compare_runs
import draw_inspector
import nv2a_capture
import run_audit
import run_title
import trace_crashes
import trace_report
import xbe_coverage
from draw_inspector import DRAW

type Row = dict[str, Any]
KERNEL = "src/cxbx/src/hle/kernel/kernel_emulation.cpp"
DISPATCHER = "src/cxbx/src/hle/kernel/dispatcher_wait.cpp"
D3D = "src/cxbx/src/hle/d3d8/d3d8_emulation.cpp"
RUNTIME = "src/cxbx/src/hle/runtime/emulation_runtime.cpp"
AUDIO = "src/cxbx/src/hle/audio/dsound_emulation.cpp"
BAD = {"fatal", "launch failed", "launcher error"}
UNKNOWN = {"unknown", "launch failed", "launcher error"}


def draw_events(log: Path) -> Iterator[tuple[int, Row]]:
    """Compare submission order without process-specific shader and resource handles."""
    with log.open(encoding="utf-8", errors="replace") as stream:
        for index, line in enumerate(stream, 1):
            if line.startswith("DRAW| ") and (m := DRAW.match(line)):
                yield index, draw_inspector.signature(draw_inspector.parse(line, m))


def compare_draws(old: Path, new: Path) -> Row | None:
    # A timed cutoff can truncate the last frame. Only compare paired records.
    for (i, a), (j, b) in zip(draw_events(old), draw_events(new), strict=False):
        changed = sorted(k for k in a.keys() & b.keys() if a[k] != b[k])
        if "stencil" in changed and min(len(a["stencil"]), len(b["stencil"])) == 1:
            if a["stencil"][0] == b["stencil"][0]:
                changed.remove("stencil")
        if changed:
            return dict(changed=changed, baseline=dict(line=i, **a), candidate=dict(line=j, **b))
    return None


def evidence(log: Path) -> Row:
    """Keep bounded stack samples and distinguish executed traps from scan misses."""
    traps: Counter[str] = Counter()
    fallback: Counter[str] = Counter()
    nvperf: Counter[str] = Counter()
    windows = 0
    shaders: dict[str, int] = {}
    hints: Row = {}
    submissions: Counter[str] = Counter()
    refused = None
    hle_draws = hle_frames = 0
    last_frame = None
    transform_windows = vertices = 0
    transform_ms = 0.0
    warnings: deque[Row] = deque(maxlen=10)
    samples: dict[str, Row] = {}
    sample: Row | None = None
    check = None
    failed_check = None
    with log.open(encoding="utf-8", errors="replace") as stream:
        for index, line in enumerate(stream, 1):
            if line.startswith("DRAW| ") and (m := DRAW.match(line)):
                hle_draws += 1
                draw = draw_inspector.parse(line, m)
                shader = draw.get("vs_hash")
                if (
                    shader
                    and shader != "00000000"
                    and (shader in submissions or len(submissions) < 256)
                ):
                    submissions[shader] += 1
                for hint in draw_inspector.observations(draw):
                    if hint not in hints:
                        hints[hint] = dict(line=index, **draw, occurrences=0)
                    hints[hint]["occurrences"] += 1
                if last_frame != m[1]:
                    hle_frames += 1
                    last_frame = m[1]
            elif line.startswith("DRAWFAIL| ") and refused is None:
                if m := re.match(
                    r"DRAWFAIL\| frame=(\d{1,10}) draw=(\d{1,10}) api=(.+?) reason=(.+)", line[:256]
                ):
                    refused = dict(
                        line=index,
                        frame=int(m[1]),
                        draw=int(m[2]),
                        api=m[3],
                        reason=m[4],
                        rerun_env=f"CXBX_D3D_DUMP_BOUND_TEXTURE={m[1]}:{m[2]}",
                    )
            elif line.startswith("VSHREPLAY| ") and len(shaders) < 256:
                if m := re.match(r"VSHREPLAY\| version=1 hash=([0-9A-Fa-f]{8}) ", line):
                    shaders.setdefault(m[1].upper(), index)
            elif line.startswith("FRMPROF| "):
                if m := re.search(r" transform=(\d{1,9}\.\d{1,6})ms vertices=(\d{1,20})\b", line):
                    transform_windows += 1
                    transform_ms += float(m[1])
                    vertices += int(m[2])
            elif line.startswith("NVPERF| "):
                times = dict(re.findall(r"\b(\w+)=(\d{1,9}\.\d{1,6})s\b", line))
                if {"wall", "pusher", "raster", "wait"} <= times.keys():
                    windows += 1
                    for phase in (
                        "wall",
                        "pusher",
                        "raster",
                        "wait",
                        "fetch",
                        "step",
                        "method",
                        "present",
                    ):
                        if phase in times:
                            nvperf[phase] += round(float(times[phase]) * 1000000)
            elif line.startswith("THREADS| tid="):
                sample = None
                if m := re.match(r"THREADS\| tid=(\S+) eip=(\S+).*guest-hits=([1-9]\d*)", line):
                    if m[1] in samples or len(samples) < 64:
                        sample = dict(line=index, eip=m[2], guest=[], returns=[])
                        samples[m[1]] = sample
            elif sample and line.startswith(("THREADS|   guest=", "THREADS|   ret=")):
                stack = sample["guest" if "guest=" in line else "returns"]
                if len(stack) < 16:
                    stack.append(line.split("=", 1)[1].strip()[:120])
            elif line.startswith("KTRACE| UNIMPLEMENTED"):
                if m := re.search(r"ordinal=(\d{1,5})\b", line):
                    traps[m[1]] += 1
            elif line.startswith("VSH| fallback"):
                if m := re.search(r"reason=(\w{1,80})", line):
                    if m[1] in fallback or len(fallback) < 64:
                        fallback[m[1]] += 1
            elif (
                line.startswith("XT| CHK ") and line.rstrip().endswith(" FAIL") and not failed_check
            ):
                failed_check = dict(line=index, check=line.strip()[:256])
            elif line.startswith("XT| #result"):
                check = line.strip()[:256]
            elif "unsupported" in line.lower() or "UNIMPLEMENTED MMIO" in line:
                warnings.append(dict(line=index, text=line.strip()[:256]))
    libraries = {}
    for name, row in xbe_coverage.runtime(log).items():
        libraries[name] = dict(
            passes=row["passes"][:8],
            hooked=len({p["address"] for p in row["patches"]}),
            xrefs=len({p["address"] for p in row["xrefs"]}),
            missed_entries=sorted(set(row["misses"])),
        )
    return dict(
        libraries=libraries,
        unimplemented_ordinals=dict(traps),
        recent_unsupported=list(warnings),
        vertex_fallbacks=dict(fallback),
        first_refused_draw=refused,
        draw_review=hints,
        shader_submissions=dict(submissions.most_common(16)),
        hle_submissions=dict(draws=hle_draws, frames=hle_frames),
        shader_capture_lines=shaders,
        vertex_profile=dict(
            windows=transform_windows,
            vertices=vertices,
            mean_ms_per_frame=round(transform_ms / transform_windows, 4)
            if transform_windows
            else None,
            ns_per_vertex=round(transform_ms * 128_000_000 / vertices, 2) if vertices else None,
        ),
        nv2a_profile=dict(windows=windows, total_us=dict(nvperf)),
        sampled_stacks=samples,
        probe_result=check,
        first_failed_check=failed_check,
    )


def profile(log: Row, vertex: Row, trace: Row) -> Row:
    """Rank observed durations separately by unit and sampling method."""
    windows = log.get("frame_windows_ms", [])
    frame = {
        name: round(sum(w[name] for w in windows) / len(windows), 4)
        for name in ("cpu_draw", "replay", "apply")
        if windows
    }
    if vertex["windows"]:
        frame["vertex_transform"] = vertex["mean_ms_per_frame"]
    durations = trace.get("durations_us", {})
    return dict(
        frame_ms=dict(sorted(frame.items(), key=lambda item: -item[1])),
        elapsed_us=dict(sorted(durations.items(), key=lambda item: -item[1]["total"])),
    )


def diagnose(
    folder: Path, run: Row, image: Path | None = None, *, watch_text: int | None = None
) -> Row:
    path = folder / "run.log"
    log = run["log"]
    state = compare_runs.outcome(run)
    audit = analyze_hang.analyze(path, watch_text=watch_text)
    detail = evidence(path)
    trace: Row = {}
    if (folder / "events.evt").is_file():
        try:
            trace = trace_report.report(folder / "events.evt", limit=1)
            trace.pop("rows")
        except (OSError, ValueError) as error:
            trace = dict(status="invalid", error=str(error))
    elif run.get("trace"):
        trace = dict(status="missing")
    findings: list[Row] = []

    def note(kind: str, what: object, source: str, action: str) -> None:
        findings.append(dict(kind=kind, evidence=what, source=source, next_check=action))

    crash = trace_crashes.identify(folder, run, image) if log.get("batch_exit") else None
    if state in BAD or state.startswith("guest error"):
        note(
            "termination",
            crash or log.get("launch_error") or log.get("fatal_messages") or state,
            RUNTIME,
            "Check the first matching guest or host fault and its caller.",
        )
    if crash:
        history = trace_report.fault_history(path, int(crash["code"], 16), int(crash["eip"], 16))
        if history:
            crash["flight_history"] = history
            note(
                "flight history at matching fault",
                history,
                RUNTIME,
                "Inspect the preceding same-slot calls. Check snapshot quality before attribution.",
            )
    probe = detail["probe_result"]
    if probe and "verdict=FAIL" in probe:
        note(
            "failed probe",
            detail["first_failed_check"] or probe,
            "tests/suite/probes",
            "Inspect the first failing guest assertion.",
        )
    expected = run.get("settings", {}).get("checkpoints", [])
    if len(log.get("checkpoints", [])) < len(expected):
        note(
            "missing checkpoint",
            expected[len(log.get("checkpoints", []))],
            RUNTIME,
            "Compare progress before this marker at the same run duration.",
        )
    if messages := audit["watch_messages"]:
        note(
            "guest diagnostic text",
            messages[0],
            RUNTIME,
            "Inspect audit.watch_messages for the preceding transfers and lock activity. "
            "A sampled message can persist after its origin.",
        )
    if locks := audit["locks"]["cycle_candidates"]:
        note(
            "possible critical-section deadlock",
            locks,
            KERNEL,
            "Confirm guest owners and blocked acquisitions in a second thread sample.",
        )
    if audit["reads_without_return"]:
        note(
            "read without observed return",
            audit["read_starts"],
            KERNEL,
            "Check whether the issuing thread was waiting at the end of the capture.",
        )
    if trace.get("open_waits"):
        note(
            "wait without observed return",
            trace["open_waits"],
            DISPATCHER,
            "Inspect wait objects and the signaling thread. A stopped capture can split a wait.",
        )
    sync = trace.get("sync", {})
    if failures := sync.get("first_failures"):
        note(
            "NT failure status",
            failures,
            failures[0]["source"],
            "Check the stage, guest caller and status. Some guests test bad handles on purpose.",
        )
    if sync.get("open_waits"):
        note(
            "open NT wait",
            sync["open_waits"],
            "src/cxbx/src/hle/kernel/object_wait.cpp",
            "Review the pinned operands and signal attempts. Capture cutoff can split a wait.",
        )
    if sync.get("failed_delivery") or sync.get("open_callbacks"):
        note(
            "audio notification",
            sync["failed_delivery"] or sync["open_callbacks"],
            "src/cxbx/src/hle/audio/dsound_stream.cpp",
            "Check FinishStreamPacketLocked and the event binding or callback return.",
        )
    if detail["unimplemented_ordinals"]:
        note(
            "executed kernel stubs",
            detail["unimplemented_ordinals"],
            "src/cxbx/src/hle/dispatch/kernel_thunk.cpp",
            "Verify the guest caller and return contract.",
        )
    for op, row in audit["first_file_issues"].items():
        if op in (
            "read",
            "read-completion",
            "write",
            "resolve",
            "short_read",
            "short_write",
            "open",
        ):
            note(
                "file observation",
                row,
                KERNEL,
                "Check path, range and caller. Optional opens and EOF can be expected.",
            )
    if trace and trace.get("status") != "ok":
        note(
            "incomplete trace",
            trace["status"],
            "tools/trace_report.py",
            "Review capture issues and drops before comparing events.",
        )
    counts = trace.get("counts", {})
    if (
        trace.get("status") == "ok"
        and counts.get("media_overlay_update", 0) >= 2
        and not counts.get("media_present")
    ):
        note(
            "overlay updates without recorded presents",
            dict(
                updates=counts["media_overlay_update"],
                audio_completed=counts.get("audio_packet_completed", 0),
            ),
            D3D,
            "Check whether the title swaps the backbuffer between video updates.",
        )
    for label, row in trace.get("highlights", {}).items():
        if label in (
            "first failed HRESULT",
            "packet failure",
            "first audio_starved",
            "wait fallback",
        ):
            source = D3D if "HRESULT" in label else DISPATCHER if "wait" in label else AUDIO
            note(label, row, source, "Inspect the surrounding events and the affected thread.")
    draws = log.get("nv2a_draws_per_frame", {})
    crcs = log.get("nv2a_crc", [])
    saved = [s for s in run.get("shots", []) if s.get("saved")]
    gpu: Row = dict(
        draw_frames=len(draws),
        draws=sum(draws.values()),
        crc_samples=len(crcs),
        distinct_crc=len({r["crc32"] for r in crcs}),
        saved_shots=len(saved),
        visible_samples=sum(run_title.capture_is_visible(s, 32) for s in saved),
        vertex_fallbacks=detail.pop("vertex_fallbacks"),
        first_refused_draw=detail.pop("first_refused_draw"),
        draw_review=detail.pop("draw_review"),
        shader_submissions=detail.pop("shader_submissions"),
        hle_submissions=detail.pop("hle_submissions"),
        bound_textures=run.get("bound_textures", []),
        shader_capture_lines=detail.pop("shader_capture_lines"),
        vertex_profile=detail.pop("vertex_profile"),
    )
    if refusal := gpu["first_refused_draw"]:
        note(
            "refused draw",
            refusal,
            D3D,
            f"Repeat with --env {refusal['rerun_env']} to inspect the bound texture.",
        )
    if gpu["shader_capture_lines"]:
        exe = Path(str(run.get("emulator", "")).replace("\\", "/"))
        build = exe.parents[2] if exe.parent.parts[-2:] == ("src", "cxbx") else Path("build-min")
        gpu["replay_argv"] = [
            str(build / "tests/host/host_vsh_recompiler_test.exe"),
            "--replay",
            str(path),
        ]
    if saved and not gpu["visible_samples"]:
        note("low-variation captures", gpu, D3D, "Check scene timing, draw counts and scanout.")
    if draws and not gpu["draws"] and not gpu["hle_submissions"]["draws"]:
        note(
            "no draws in sampled frames",
            len(draws),
            "src/cxbx/src/hw/nv2a",
            "Inspect submission and PFIFO progress before rasterization.",
        )
    timing = compare_runs.timing(run)
    return dict(
        schema_version=1,
        profile=profile(log, gpu["vertex_profile"], trace),
        title=run.get("title"),
        provenance=run.get("provenance"),
        recorded_outcome=run.get("outcome"),
        outcome=state,
        findings=findings,
        progress=dict(
            checkpoints=log.get("checkpoints", []),
            milestones=log.get("milestones", []),
            expected=expected,
            first_missing=expected[len(log.get("checkpoints", []))]
            if len(log.get("checkpoints", [])) < len(expected)
            else None,
            elapsed_seconds=run.get("elapsed_seconds"),
            last_events=audit.pop("last_progress"),
        ),
        gpu=gpu,
        host_frame_ms=timing,
        trace=trace,
        audio=run.get("audio"),
        audit=audit,
        **detail,
    )


def compare_graphics(old: Path, new: Path, baseline: Row, run: Row, frame: int | None) -> Row:
    # Only use runner-generated names under the supplied run directories.
    paths = []
    targets = []
    for folder, item in ((old, baseline), (new, run)):
        capture = item.get("pushbuffer_capture") or {}
        target = capture.get("target_frame")
        if type(target) is not int or not 0 <= target <= 0xFFFFFFFF or not capture.get("complete"):
            return dict(verdict="inconclusive", reason="missing complete frame capture")
        path = folder / f"frame{target:05d}.nv2acap"
        if path.is_symlink() or path.resolve().parent != folder.resolve():
            return dict(verdict="inconclusive", reason="invalid capture path")
        paths.append(path)
        targets.append(target)
    if targets[0] != targets[1] or (frame is not None and frame != targets[0]):
        return dict(verdict="inconclusive", reason="capture frame mismatch", first_frame=frame)
    try:
        for path in paths:
            with path.open("rb") as stream:
                raw = stream.read(nv2a_capture.HEADER.size)
            if (
                len(raw) != nv2a_capture.HEADER.size
                or nv2a_capture.HEADER.unpack(raw)[4] != targets[0]
            ):
                return dict(verdict="inconclusive", reason="capture header frame mismatch")
        diff = nv2a_capture.compare_captures(paths[0], paths[1])
    except (OSError, nv2a_capture.CaptureError) as error:
        return dict(verdict="inconclusive", reason=str(error))
    result: Row = dict(
        verdict="match" if diff["equal"] else "different",
        frame=targets[0],
        first_divergence=diff["first_divergence"],
        categories=diff["categories"],
        source="src/cxbx/src/hw/nv2a",
        next_check="Compare PFIFO input and the first changed PGRAPH state checkpoint.",
    )
    if not diff["equal"]:
        try:
            replay = nv2a_capture.compare_pgraph_replays(paths[0], paths[1])
            result["pgraph"] = dict(
                verdict="match" if replay["equal"] else "different",
                first_divergence=replay["first_divergence"],
            )
        except (OSError, nv2a_capture.CaptureError) as error:
            result["pgraph"] = dict(verdict="inconclusive", reason=str(error))
    return result


def compare(old: Path, new: Path, baseline: Row, run: Row, args: argparse.Namespace) -> Row:
    result = compare_runs.compare(baseline, run, args.max_slowdown)
    result["file_sequence"] = run_audit.compare_files(old / "run.log", new / "run.log")
    result["first_draw_difference"] = compare_draws(old / "run.log", new / "run.log")
    mismatch = compare_runs.input_mismatches(baseline, run)
    if baseline.get("pushbuffer_capture") or run.get("pushbuffer_capture"):
        result["graphics"] = (
            dict(verdict="inconclusive", reason=mismatch[0])
            if mismatch
            else compare_graphics(old, new, baseline, run, result["first_frame"])
        )
    if args.thread is not None:
        data = trace_report.report(
            new / "events.evt",
            trace_report.Selection(args.thread),
            limit=9,
            baseline=old / "events.evt",
            baseline_thread=args.baseline_thread,
            ignore=("elapsed_ms", "wait_id", "object", "seq", "handle"),
        )
        result["trace_sequence"] = data["comparison"]
        result["trace_sequence"]["current_rows"] = data["rows"]
        result["sync_comparison"] = result["trace_sequence"].pop("sync_comparison")
    elif all((folder / "events.evt").is_file() for folder in (old, new)):
        result["sync_comparison"] = trace_report.sync_files(old / "events.evt", new / "events.evt")
    if "sync_comparison" in result and mismatch:
        result["sync_comparison"] = dict(verdict="inconclusive", reason=mismatch[0])
    for key in ("file_sequence", "trace_sequence"):
        if key in result and result["reasons"]:
            result[key]["verdict"] = "inconclusive"
    return result


def regression(result: Row) -> int:
    """Git bisect only on a trusted baseline and explicit failed objectives."""
    a, b = result["outcomes"]
    if (
        result["reasons"]
        or a in BAD
        or a == "unknown"
        or a.startswith("guest error")
        or b in UNKNOWN
    ):
        return 125
    if b == "fatal" or b.startswith("guest error") or result["first_missing_checkpoint"]:
        return 1
    if any(key.endswith("_slowdown_percent") for key in result["changes"]):
        return 1
    if result.get("trace_sequence", {}).get("verdict", "match") != "match":
        return 125
    if result.get("first_draw_difference") or any(
        result.get(key, {}).get("verdict") == "different"
        for key in ("file_sequence", "sync_comparison", "graphics")
    ):
        return 125
    return 0 if result["verdict"] == "match" else 125


def capture(args: argparse.Namespace) -> tuple[Path, list[str]]:
    if not args.target.is_file():
        raise ValueError(f"missing XBE {args.target}")
    base = args.out or Path(__file__).resolve().parent / "run"
    base.mkdir(exist_ok=True, parents=True)
    root = Path(tempfile.mkdtemp(prefix="diagnose-", dir=base))
    cmd = [
        str(args.target),
        "--seconds",
        str(args.seconds),
        "--shots",
        str(args.shots),
        "--out",
        str(root),
        "--compact-mmio",
        "--trace-preset",
        "sound",
        "--host-channel",
        "d3d",
    ]
    if args.data_root is None:
        cmd.append("--isolated-data")
    else:
        cmd.extend(["--data-root", str(args.data_root)])
    if args.exe:
        cmd.extend(["--exe", str(args.exe)])
    env = [
        "CXBX_FILEIO_TRACE=1",
        "CXBX_HLE_TRACE=1",
        "CXBX_FRAME_PROFILE=1",
        "CXBX_NV2A_CRC=1",
        "CXBX_NV2A_PERF=1",
    ]
    if args.locks:
        env.extend(["CXBX_SYNC_TRACE=1", "CXBX_THREAD_SAMPLE_MS=2000"])
    if address := getattr(args, "watch_text", None):
        env.extend(["CXBX_FENCE_DUMP=1", f"CXBX_WATCH_MEM={address:X},128", "CXBX_SYNC_TRACE=1"])
    if args.gpu:
        cmd.extend(["--host-channel", "nv2a"])
        env.extend(["CXBX_NV2A_DRAW_TRACE=1", "CXBX_D3D_DRAW_TRACE=1", "CXBX_VSH_DRAW_CAPTURE=1"])
    for value in env + args.env:
        cmd.extend(["--env", value])
    for marker in args.checkpoint:
        cmd.extend(["--checkpoint", marker])
    with contextlib.redirect_stdout(sys.stderr):
        if run_title.main(cmd):
            raise ValueError(f"title runner failed in {root}")
    summaries = list(root.glob("*/summary.json"))
    if len(summaries) != 1:
        raise ValueError(f"expected a single summary in {root}")
    return summaries[0].parent, cmd


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("target", type=Path, help="saved run directory, summary.json or explicit .xbe")
    ap.add_argument("--baseline", type=Path, help="reference run directory")
    ap.add_argument("--draw-frame", type=int, help="write the HLE draw inspector for one frame")
    ap.add_argument(
        "--image", type=Path, help="read-only XBE for offline guest call-site verification"
    )
    ap.add_argument("--thread", type=int, help="also compare binary events on this producer slot")
    ap.add_argument("--baseline-thread", type=int)
    ap.add_argument("--max-slowdown", type=float, metavar="PERCENT")
    ap.add_argument(
        "--bisect", action="store_true", help="exit 0 good, 1 regression, 125 uncertain"
    )
    ap.add_argument("--json", action="store_true", help="print full JSON")
    ap.add_argument(
        "--watch-text",
        type=analyze_hang.watch_address,
        help="sample 128 bytes at a guest hex address or decode an existing watchdog log",
    )
    live = ap.add_argument_group("XBE capture")
    live.add_argument("--out", type=Path)
    live.add_argument("--exe", type=Path)
    live.add_argument(
        "--data-root", type=Path, help="reuse a dedicated writable save and cache directory"
    )
    live.add_argument("--seconds", type=float, default=30)
    live.add_argument("--shots", type=int, default=3)
    live.add_argument(
        "--locks", action="store_true", help="enable verbose lock and thread sampling"
    )
    live.add_argument(
        "--gpu",
        action="store_true",
        help="enable verbose NV2A and D3D draws and capture CPU vertex shaders",
    )
    live.add_argument("--env", action="append", default=[])
    live.add_argument("--checkpoint", action="append", default=[])
    args = ap.parse_args()
    if args.draw_frame is not None:
        if not 0 <= args.draw_frame <= 0xFFFFFFFF:
            ap.error("--draw-frame requires a nonnegative 32-bit frame number")
        args.gpu = True
    if args.baseline_thread is not None and args.thread is None:
        ap.error("--baseline-thread requires --thread")
    if (
        args.bisect or args.max_slowdown is not None or args.thread is not None
    ) and not args.baseline:
        ap.error("comparison requires --baseline")
    try:
        live_run = args.target.suffix.lower() == ".xbe" and not args.target.is_dir()
        if live_run:
            folder, cmd = capture(args)
        else:
            folder = args.target.parent if args.target.name == "summary.json" else args.target
        run = compare_runs.load(folder)
        report = diagnose(
            folder, run, args.target if live_run else args.image, watch_text=args.watch_text
        )
        if args.draw_frame is not None:
            report["gpu"]["draw_report"] = draw_inspector.write(folder, args.draw_frame).name
        if live_run:
            report["run_title_args"] = cmd
        if args.baseline:
            report["comparison"] = compare(
                args.baseline, folder, compare_runs.load(args.baseline), run, args
            )
        report["folder"] = str(folder)
        output = json.dumps(report, indent=2, allow_nan=False)
        if live_run:
            (folder / "diagnosis.json").write_text(output + "\n", encoding="utf-8")
        if args.json:
            print(output)
        else:
            print(f"{folder}  {report['outcome']}")
            if report["outcome"] == "unknown" and report["recorded_outcome"]:
                print("Archived outcome", report["recorded_outcome"])
            if report["probe_result"]:
                print(report["probe_result"])
            print(
                "File operations",
                report["audit"]["file_events"],
                "GPU",
                report["gpu"]["crc_samples"],
                "frame checksums",
            )
            if report["host_frame_ms"]:
                print("Frame time (ms)", report["host_frame_ms"]["frame"])
            if report["gpu"]["hle_submissions"]["draws"]:
                print("HLE draw submissions", report["gpu"]["hle_submissions"])
            if html := report["gpu"].get("draw_report"):
                print("Draw inspector", folder / html)
            for hint, row in report["gpu"]["draw_review"].items():
                print(
                    "Review",
                    hint,
                    "first at",
                    row["frame"],
                    row["draw"],
                    "count",
                    row["occurrences"],
                )
            if costs := report["profile"]["elapsed_us"]:
                print("Longest total event durations (us)", list(costs.items())[:5])
            if "bound_textures" in run:
                print("Bound textures saved", len(run["bound_textures"]), folder / "textures")
            if argv := report["gpu"].get("replay_argv"):
                print("Shader replay arguments", json.dumps(argv))
            if report["gpu"]["vertex_profile"]["windows"]:
                print("CPU vertex transforms", report["gpu"]["vertex_profile"])
            if live_run:
                print("Report", folder / "diagnosis.json")
            for item in report["findings"]:
                if item["kind"] in {"NT failure status", "open NT wait"}:
                    for call in item["evidence"]:
                        print(
                            item["kind"],
                            call["op"],
                            call["caller"],
                            f"t{call['thread']} #{call['lseq']}",
                            call.get("stage", ""),
                            call.get("status", ""),
                        )
                        for obj in call.get("history", []):
                            print("  ", obj["handle"], "resource", obj["resource"] or "unknown")
                            for signal in obj["signal_attempts"]:
                                print(
                                    "    ",
                                    signal["op"],
                                    f"t{signal['thread']} #{signal['lseq']}",
                                    signal.get("status", "pending"),
                                )
                else:
                    print(item["kind"], str(item["evidence"])[:240])
                print(" ", item["source"], item["next_check"])
            if not report["findings"]:
                print("No selected failure markers found. Review progress against a known run.")
            if args.baseline:
                c = report["comparison"]
                print("Run summary comparison", c["verdict"], *c["reasons"])
                if c["first_frame"] is not None:
                    print("First sampled frame difference", c["first_frame"])
                if c["first_draw_difference"]:
                    print("First draw difference", c["first_draw_difference"])
                if change := c.get("sync_comparison"):
                    trace_report.print_sync_comparison(change)
                if graphics := c.get("graphics"):
                    print(
                        "NV2A comparison",
                        graphics["verdict"],
                        graphics.get("reason", ""),
                        str(graphics.get("first_divergence") or "")[:240],
                    )
                    if replay := graphics.get("pgraph"):
                        divergence = replay.get("first_divergence") or {}
                        print(
                            "PGRAPH replay",
                            replay["verdict"],
                            replay.get("reason", ""),
                            str(divergence.get("state_diff") or "")[:240],
                        )
                for key in ("file_sequence", "trace_sequence"):
                    if key in c:
                        print(key, c[key]["verdict"], c[key]["first_difference"])
        return regression(report["comparison"]) if args.bisect else 0
    except (OSError, ValueError, TypeError, KeyError, AttributeError, SystemExit) as error:
        print(f"diagnose: {error}", file=sys.stderr)
        return 125 if args.bisect else 2


if __name__ == "__main__":
    sys.exit(main())
