#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare Vulkan frame costs and inspect the slowest draws of a title run."""

import argparse
import json
import re
import statistics
from collections import Counter
from html import escape
from pathlib import Path
from typing import Any

import draw_inspector
import trace_crashes

type Row = dict[str, Any]
TIMES = ("wall", "draw", "texture", "wait", "acquire", "present", "gpu")
VULKAN_COUNTS = ("draws", "uploads", "bytes", "submits", "reads")
FIELDS = ("frame", *TIMES, *VULKAN_COUNTS)
COST_FIELDS = (
    "guest",
    "returns",
    "cpu_draw",
    "deferred",
    "clip",
    "range",
    "checks",
    "stage",
    "submit",
)
COSTS = re.compile(
    r"D3DCOST\| v=1 "
    + " ".join(
        key + (r"=(-1|\d{1,18})" if key == "guest" else r"=(\d{1,18})") for key in COST_FIELDS
    )
)
TEXTURE_COUNTS = (
    "hits",
    "cold",
    "changed",
    "uncached",
    "reuploads",
    "superseded",
    "indexed",
    "palette_changes",
    "drains",
)
BYTE_COUNTS = ("byte_binds", "palette_binds", "texels")
BYTE_TEXTURE = re.compile(
    r"D3DTEX\| v=1 byte_binds=(\d{1,10}) palette_binds=(\d{1,10}) "
    r"texels=(\d{1,18}) expand=(\d{1,18})"
)
SCANOUT = re.compile(
    r"VKSCANOUT\| v=1 frame=(\d{1,10}) width=([1-9]\d{0,9}) height=([1-9]\d{0,9}) copy=(\d{1,18})"
)
COUNTS = (*VULKAN_COUNTS, "returns", "checks", *TEXTURE_COUNTS, *BYTE_COUNTS)
TEXTURE_TIMES = ("decode", "copy")
TEXTURE_FIELDS = (*TEXTURE_COUNTS, *TEXTURE_TIMES)
TEXTURE = re.compile(
    r"VKTEXCOST\| v=1 frame=(\d{1,10}) "
    + " ".join(field + r"=(\d{1,18})" for field in TEXTURE_FIELDS)
)
PREFIX = "VULKAN| profile "
RECORD = re.compile(
    re.escape(PREFIX)
    + r"v=1 "
    + " ".join(key + (r"=(-1|\d{1,18})" if key == "gpu" else r"=(\d{1,18})") for key in FIELDS)
)
GUEST = re.compile(r"THREADS\| tid=0x[0-9A-Fa-f]+ eip=(0x[0-9A-Fa-f]{8}) \(guest\+")
RETURN = re.compile(r"THREADS\|   ret=(0x[0-9A-Fa-f]{8}) \(guest\+")
TRANSFORM = re.compile(r"FRMPROF\| .{0,180}transform=(\d{1,9}\.\d{1,6})ms")
CPU = re.compile(r"D3DSTAT\| v=1 transform_us=(\d{1,18}) max_us=(\d{1,18}) shader=([0-9A-F]{8})")
LIMIT = 60_000
SHADER_FIELDS = ("draws", "changes", "vertices", "tail", "transform_us", "execute_us")
SHADER = re.compile(
    r"VSHCOST\| v=1 hash=([0-9A-F]{8}) "
    + " ".join(field + r"=(\d{1,18})" for field in SHADER_FIELDS)
)
READ = re.compile(
    r"D3DREAD\| v=1 kind=(range|texture|descriptor|vertices|palette) "
    r"calls=([1-9]\d{0,17}) bytes=(\d{1,18}) us=(\d{1,18})"
)
OVERFLOW = re.compile(r"VSHCOST\| overflow draws=(\d{1,18})")


def scan(log: Path) -> tuple[list[Row], Row]:
    rows: list[Row] = []
    guest: Counter[str] = Counter()
    callers: Counter[str] = Counter()
    transform_sum = 0.0
    windows = 0
    shaders: dict[str, Counter[str]] = {}
    reads: dict[str, Counter[str]] = {}
    omitted = 0
    cpu: Row = {}
    draw = None
    invalid = missing = resets = 0
    previous = -1
    scanout: tuple[int, int, int, int] | None = None
    texture: tuple[int, Row] | None = None
    with log.open(encoding="utf-8", errors="replace") as stream:
        for index, line in enumerate(stream, 1):
            if line.startswith("DRAW|") and (match := draw_inspector.DRAW.match(line)):
                draw = int(match[1])
            elif line.startswith("THREADS|") and (match := GUEST.match(line)):
                if match[1] in guest or len(guest) < 4096:
                    guest[match[1]] += 1
            elif line.startswith("THREADS|") and (match := RETURN.match(line)):
                if match[1] in callers or len(callers) < 4096:
                    callers[match[1]] += 1
            elif line.startswith("FRMPROF|") and (match := TRANSFORM.match(line)):
                transform_sum += float(match[1])
                windows += 1
            elif line.startswith("D3DREAD|"):
                if match := READ.fullmatch(line.rstrip()):
                    reads.setdefault(match[1], Counter()).update(
                        calls=int(match[2]), bytes=int(match[3]), us=int(match[4])
                    )
                else:
                    invalid += 1
            elif line.startswith("VSHCOST|"):
                if match := OVERFLOW.fullmatch(line.rstrip()):
                    omitted += int(match[1])
                elif match := SHADER.fullmatch(line.rstrip()):
                    key = match[1]
                    counts = dict(zip(SHADER_FIELDS, map(int, match.groups()[1:]), strict=True))
                    if (
                        not counts["vertices"]
                        or not counts["draws"]
                        or counts["tail"] > counts["vertices"]
                    ):
                        invalid += 1
                    elif key not in shaders and len(shaders) >= 4096:
                        omitted += counts["draws"]
                    else:
                        shaders.setdefault(key, Counter()).update(counts)
                else:
                    invalid += 1
            elif line.startswith("D3DCOST|"):
                cpu = {}
                if match := COSTS.fullmatch(line.rstrip()):
                    cpu.update(zip(COST_FIELDS, map(int, match.groups()), strict=True))
                    if cpu["guest"] < 0:
                        cpu["returns"] = -1
                else:
                    invalid += 1
            elif line.startswith("D3DSTAT| v=1 ") and (match := CPU.fullmatch(line.rstrip())):
                cpu.update(transform=int(match[1]), longest=int(match[2]), shader=match[3])
            elif line.startswith("D3DTEX|"):
                if (
                    (byte := BYTE_TEXTURE.fullmatch(line.rstrip()))
                    and "stage" in cpu
                    and "expand" not in cpu
                    and int(byte[2]) <= int(byte[1])
                ):
                    cpu.update(zip((*BYTE_COUNTS, "expand"), map(int, byte.groups()), strict=True))
                else:
                    invalid += 1
            elif line.startswith("VKSCANOUT|"):
                if scanout is None and (raw := SCANOUT.fullmatch(line.rstrip())):
                    scanout = (int(raw[1]), int(raw[2]), int(raw[3]), int(raw[4]))
                else:
                    invalid += 1
                    scanout = None
            elif line.startswith("VKTEXCOST|"):
                if texture is not None:
                    invalid += 1
                    texture = None
                if detail := TEXTURE.fullmatch(line.rstrip()):
                    texture = (
                        int(detail[1]),
                        dict(zip(TEXTURE_FIELDS, map(int, detail.groups()[1:]), strict=True)),
                    )
                else:
                    invalid += 1
            elif line.startswith(PREFIX):
                external, scanout = scanout, None
                pending, texture = texture, None
                if not (match := RECORD.fullmatch(line.rstrip())):
                    invalid += 1
                    draw = None
                    cpu = {}
                    continue
                row: Row = dict(zip(FIELDS, map(int, match.groups()), strict=True))
                frame = row["frame"]
                row.update(dict.fromkeys((*TEXTURE_FIELDS, *BYTE_COUNTS, "expand"), -1))
                row.update(scanout=-1, scanout_width=0, scanout_height=0)
                if external is not None:
                    if external[0] == frame:
                        row.update(
                            scanout_width=external[1],
                            scanout_height=external[2],
                            scanout=external[3],
                        )
                    else:
                        invalid += 1
                if pending is not None:
                    if pending[0] == frame:
                        row.update(pending[1])
                    else:
                        invalid += 1
                if frame == 0:
                    resets += int(previous >= 0)
                elif frame <= previous:
                    invalid += 1
                    draw = None
                    cpu = {}
                    continue
                else:
                    missing += frame - previous - 1
                    row.update(line=index, draw_frame=draw, transform=-1, longest=-1, shader=None)
                    row.update(dict.fromkeys(COST_FIELDS, -1))
                    row.update(cpu)
                    row["prepare"] = -1
                    if row["cpu_draw"] >= 0 and row["transform"] >= 0:
                        # Individual components are truncated to whole microseconds.
                        rest = row["cpu_draw"] - row["transform"] - row["clip"] - row["submit"]
                        row["prepare"] = max(0, rest) if rest >= -2 else -1
                    rows.append(row)
                draw = None
                cpu = {}
                previous = frame
                if len(rows) == LIMIT:
                    break
    return rows, {
        "malformed": invalid + int(texture is not None) + int(scanout is not None),
        "missing": missing,
        "resets": resets,
        "limit_reached": len(rows) == LIMIT,
        "guest_returns": dict(callers.most_common(10)),
        "guest_pc_samples": dict(guest.most_common(10)),
        "mean_transform_ms": round(transform_sum / windows, 3) if windows else None,
        "read_totals": [
            {"kind": key, **values}
            for key, values in sorted(reads.items(), key=lambda item: item[1]["us"], reverse=True)
        ],
        "shader_draws_omitted": omitted,
        "shader_totals": [
            {"hash": key, **values}
            for key, values in sorted(
                shaders.items(), key=lambda item: item[1]["transform_us"], reverse=True
            )[:20]
        ],
    }


CPU_TIMES = (
    "guest",
    "cpu_draw",
    "prepare",
    "transform",
    "longest",
    "clip",
    "submit",
    "deferred",
    "stage",
    "range",
)
MEASUREMENTS = (*TIMES, *CPU_TIMES, *TEXTURE_TIMES, "expand", "scanout", *COUNTS)


def averages(rows: list[Row]) -> Row:
    result: Row = {}
    for key in MEASUREMENTS:
        values = [r[key] for r in rows if r[key] >= 0]
        result[key] = (
            round(statistics.mean(values) / (1000 if key not in COUNTS else 1), 3)
            if values
            else None
        )
    return result


def summarize(rows: list[Row]) -> Row:
    if not rows:
        raise ValueError("no complete Vulkan frame intervals")
    ordered = sorted(rows, key=lambda r: r["wall"])
    size = max(1, len(ordered) // 10)
    return {
        "frames": len(rows),
        "median_ms": statistics.median(r["wall"] for r in rows) / 1000,
        "p95_ms": ordered[(95 * len(rows) - 1) // 100]["wall"] / 1000,
        "p99_ms": ordered[(99 * len(rows) - 1) // 100]["wall"] / 1000,
        "within_60hz": sum(r["wall"] <= 16_667 for r in rows),
        "fast": averages(ordered[:size]),
        "slow": averages(ordered[-size:]),
        "worst": ordered[-1],
        "wait_bound": sum(1 for r in rows if r["wait"] >= 1000 and 2 * r["wait"] >= r["wall"]),
        "gpu_samples": sum(1 for r in rows if r["gpu"] >= 0),
    }


def frame_range(folder: Path, first: int, last: int) -> Row:
    """Measure a contiguous scene without changing the full-run report."""
    if not 1 <= first <= last:
        raise ValueError("expected 1 <= FIRST <= LAST")
    rows, diagnostics = scan(folder / "run.log")
    if diagnostics["resets"] or diagnostics["malformed"]:
        raise ValueError("ambiguous frame range due to reset or malformed records")
    selected = [row for row in rows if first <= row["frame"] <= last]
    if len(selected) != last - first + 1:
        raise ValueError("incomplete frame range")
    if any(row["wall"] <= 0 for row in selected):
        raise ValueError("nonpositive frame interval")
    stats = summarize(selected)
    return {
        "first": first,
        "last": last,
        "frames": stats["frames"],
        "fps": round(1_000_000 * len(selected) / sum(row["wall"] for row in selected), 3),
        "median_ms": stats["median_ms"],
        "p95_ms": stats["p95_ms"],
        "p99_ms": stats["p99_ms"],
        "within_60hz": stats["within_60hz"],
        "median_draws": statistics.median(row["draws"] for row in selected),
        "gpu_samples": stats["gpu_samples"],
        "mean_ms": {key: value for key, value in averages(selected).items() if key in TIMES},
    }


def guest_labels(folder: Path, stats: Row, title: str) -> dict[str, str]:
    labels: dict[str, str] = {}
    path = folder / "symbols.txt"
    if not title and (summary := folder / "summary.json").is_file():
        try:
            if summary.stat().st_size <= 4 * 1024 * 1024:
                data = json.loads(summary.read_bytes())
                candidate = data.get("title_id") if isinstance(data, dict) else None
                if isinstance(candidate, str) and re.fullmatch(r"[0-9a-fA-F]{8}", candidate):
                    title = candidate
        except OSError, ValueError, RecursionError:
            pass
    if not title or not path.is_file() or path.stat().st_size > 4 * 1024 * 1024:
        return labels
    for pc in stats["guest_pc_samples"].keys() | stats["guest_returns"].keys():
        section, symbol = trace_crashes.guest_location(path, int(pc, 16), title)
        if section != pc:
            labels[pc] = " ".join([pc, section, symbol or ""]).strip()
    return labels


def timeline(rows: list[Row]) -> str:
    """Keep short stalls visible even in long sessions."""
    width = min(len(rows), 400)
    peak = max(1, max(r["wall"] for r in rows))
    bars = []
    for i in range(width):
        start = i * len(rows) // width
        end = (i + 1) * len(rows) // width
        r = max(rows[start:end], key=lambda row: row["wall"])
        height = max(1, 150 * r["wall"] / peak)
        color = "#fbb669" if r["wait"] >= 1000 and 2 * r["wait"] >= r["wall"] else "#79e0ca"
        bars.append(
            f'<rect x="{i}" y="{150 - height:.2f}" width="1" height="{height:.2f}" fill="{color}">'
            f"<title>Present {r['frame']} at line {r['line']} | {r['wall'] / 1000:.3f} ms | "
            f"queue wait {r['wait'] / 1000:.3f} ms | {r['draws']} draws</title></rect>"
        )
    return (
        f'<svg viewBox="0 0 {width} 150" preserveAspectRatio="none" width="100%" height="150" '
        f'role="img" aria-label="Peak wall time by interval group">{"".join(bars)}</svg>'
    )


def read_table(stats: Row) -> str:
    if not stats["read_totals"]:
        return ""
    rows = "".join(
        f"<tr><td>{item['kind']}</td><td>{item['calls']:,}</td><td>{item['bytes']:,}</td>"
        f"<td>{item['us'] / 1000:.2f}</td><td>{item['us'] / item['calls']:.3f}</td></tr>"
        for item in stats["read_totals"]
    )
    return f"""<h2>Guest memory checks</h2>
<p>Totals cover complete 128-swap windows. Requested bytes include repeated reads and
failed attempts. Range checks query memory protection without copying those bytes.</p>
<div><table><tr><th>Kind</th><th>Calls</th><th>Requested bytes</th>
<th>Total (ms)</th><th>Mean (us/call)</th></tr>{rows}</table></div>"""


def shader_table(stats: Row) -> str:
    if not stats["shader_totals"]:
        return ""
    rows = ""
    for item in stats["shader_totals"]:
        rows += (
            f"<tr><td>{item['hash']}</td><td>{item['draws']:,}</td><td>{item['changes']:,}</td>"
            f"<td>{item['vertices']:,}</td><td>{item['tail']:,}</td>"
            f"<td>{item['transform_us'] / 1000:.2f}</td><td>{item['execute_us'] / 1000:.2f}</td>"
            f"<td>{1000 * item['execute_us'] / item['vertices']:.1f}</td></tr>"
        )
    return f"""<h2>CPU vertex shaders by total time</h2>
<p>Up to 20 shaders from complete 128-swap windows. Transform includes input decoding,
execution and projection. Execution includes projection and parallel scheduling.
Tail counts vertices left over after grouping by four.
The changes column counts switches to this shader.</p>
<div><table><tr><th>Hash</th><th>Draws</th><th>Changes</th><th>Vertices</th><th>Tail</th>
<th>Transform (ms)</th><th>Execution (ms)</th><th>Execution (ns/vertex)</th></tr>
{rows}</table></div>"""


def write(folder: Path, title: str = "") -> Row:
    rows, diagnostics = scan(folder / "run.log")
    stats = {**summarize(rows), **diagnostics, "report": "frames.html"}
    # Raw NV2A titles never reach the HLE Swap that emits FRMPROF.
    # Require an uninterrupted scanout stream before forming comparable windows.
    if not any(diagnostics[k] for k in ("malformed", "missing", "resets", "limit_reached")) and all(
        r["scanout"] >= 0 for r in rows
    ):
        stats["scanout_windows_ms"] = [
            sum(r["wall"] for r in rows[i : i + 128]) / 128_000
            for i in range(0, len(rows) - 127, 128)
        ]
    ordered = sorted(rows, key=lambda r: r["wall"])
    links: dict[int, str] = {}
    for r in (ordered[0], ordered[-1]):
        frame = r["draw_frame"]
        if frame is not None and frame not in links:
            try:
                links[frame] = draw_inspector.write(folder, frame).name
            except OSError, ValueError:
                continue
    comparison = ""
    for field in MEASUREMENTS:
        unit = " (ms)" if field not in COUNTS else ""
        low, high = stats["fast"][field], stats["slow"][field]
        delta = "-" if low is None or high is None else f"{high - low:+.3f}"
        comparison += (
            f"<tr><th>{field}{unit}</th><td>{low if low is not None else '-'}</td>"
            f"<td>{high if high is not None else '-'}</td><td>{delta}</td></tr>"
        )
    details: list[tuple[str, tuple[str, ...]]] = [
        ("CPU draw costs", ("wall", *CPU_TIMES, "returns", "checks")),
        ("Vulkan costs", (*TIMES, *VULKAN_COUNTS)),
    ]
    if any(row["expand"] >= 0 for row in rows):
        details.append(("Byte texture preparation", ("stage", "expand", *BYTE_COUNTS)))
    if any(row["scanout"] >= 0 for row in rows):
        details.append(("Raw scanout", ("wall", "scanout", "acquire", "present", "wait")))
    if any(row["hits"] >= 0 for row in rows):
        details.append(("2D texture uploads", ("bytes", "uploads", *TEXTURE_FIELDS)))
    tables = [
        f"<h3>{heading}</h3><div><table><tr><th>Present</th><th>HLE</th><th>Line</th>"
        + "".join(f"<th>{key}</th>" for key in fields)
        + ("<th>Shader</th>" if "transform" in fields else "")
        + "</tr>"
        for heading, fields in details
    ]
    for r in [ordered[0], *reversed(ordered[max(1, len(rows) - 20) :])]:
        frame = r["draw_frame"]
        label = (
            f'<a href="{links[frame]}">{frame}</a>'
            if frame in links
            else str(frame if frame is not None else "-")
        )
        for i, (_, fields) in enumerate(details):
            tables[i] += f"<tr><td>{r['frame']}</td><td>{label}</td><td>{r['line']}</td>"
            for k in fields:
                v = r[k]
                value = "-" if v < 0 else f"{v / 1000:.3f}" if k not in COUNTS else str(v)
                tables[i] += f"<td>{value}</td>"
            if "transform" in fields:
                tables[i] += f"<td>{r['shader'] or '-'}</td>"
            tables[i] += "</tr>"
    notes = [
        f"{stats['malformed']} malformed records, {stats['missing']} missing intervals, "
        f"{stats['resets']} resets."
    ]
    if stats["limit_reached"]:
        notes.append(f"Report capped at {LIMIT:,} intervals.")
    if stats["shader_draws_omitted"]:
        notes.append(
            f"Shader tracking capacity exceeded for {stats['shader_draws_omitted']:,} draws."
        )
    if (cost := stats["mean_transform_ms"]) is not None:
        notes.append(
            f"CPU vertex transforms averaged {cost} ms per frame across complete 128-swap windows."
        )
    labels = guest_labels(folder, stats, title)
    stats["guest_labels"] = labels
    if stats["guest_returns"]:
        notes.append(
            "Frequent guest return addresses (includes waiting threads) "
            + ", ".join(
                f"{labels.get(pc, pc)} ({count})" for pc, count in stats["guest_returns"].items()
            )
        )
    if stats["guest_pc_samples"]:
        notes.append(
            "Guest instruction addresses by sample count "
            + ", ".join(
                f"{labels.get(pc, pc)} ({count})" for pc, count in stats["guest_pc_samples"].items()
            )
        )
    page = f"""<!doctype html><html lang="en"><meta charset="utf-8">
<title>Frame costs</title><style>
body{{font:16px system-ui;background:#101920;color:#e1ebef;margin:3vw}}
table{{border-collapse:collapse;font-variant-numeric:tabular-nums}}
div{{overflow-x:auto}}div tr>:first-child{{position:sticky;left:0;background:#172a36}}
th,td{{padding:.42em .75em;text-align:right;border-bottom:1px solid #334753}}
h2,a{{color:#79e0ca}}p{{max-width:84ch;line-height:1.55}}tr:hover{{background:#224152}}
svg{{background:#172a36}}rect:hover{{fill:white}}
</style><h1>Vulkan frame costs</h1>
<p>{stats["frames"]:,} intervals &middot; Median {stats["median_ms"]:.2f} ms &middot;
95th percentile {stats["p95_ms"]:.2f} ms &middot; 99th percentile {stats["p99_ms"]:.2f} ms
&middot; GPU samples {stats["gpu_samples"]:,}</p>
<p>At a 60 Hz reference, {stats["within_60hz"]:,} intervals
({100 * stats["within_60hz"] / stats["frames"]:.1f}%) took at most 16.667 ms.
This includes menus and loading. Some titles use a lower presentation rate.</p>
<p>Queue waits took at least 1 ms and half the interval in {stats["wait_bound"]:,} frames.
CPU draw and texture times include any waits inside those calls. GPU execution overlaps host time.
Wall time includes pacing and guest work. A dash means unavailable.</p>
<p>{escape(" ".join(notes))}</p>
<h2>Frame time over the run</h2>
<p>Each bar shows the longest interval in a group of consecutive frames.
Orange marks intervals dominated by queue waits. Hover for the frame and log line.
The tallest bar measures {stats["worst"]["wall"] / 1000:.3f} ms.</p>
{timeline(rows)}
{shader_table(stats)}
{read_table(stats)}
<h2>Fastest and slowest tenths</h2>
<p>Guest measures elapsed time in guest mode on the presenting thread, including interruptions.
The returns column counts transfers back to the host. CPU draw includes preparation, transforms,
clipping and submission for software vertex shaders. Preparation is the remainder after
the other three. Deferred measures state updates and stage measures texture staging.
Range measures memory validation across calls and can overlap other columns.
The checks column counts calls to the memory validator.
Expand measures byte texture conversion inside stage. Palette binds are a subset of byte binds.
Scanout measures scaling and copying a raw guest frame before presentation.
GPU time includes the raw upload when the queue supports timestamp queries.</p>
<p>For 2D textures, hits skip an upload. Cold uploads lack a comparable snapshot.
Changed uploads differ from a previous snapshot. Uncached sources have no snapshot.
Reuploads reuse a texture entry in one interval. Superseded updates were replaced
before a draw. Palette changes include changes
to the index layout with identical pixel indices. Drains count staging overflows.
Decode and copy measure format conversion and writing staging memory.
Overall uploads and bytes include other texture types.</p>
<table><tr><th>Measurement</th><th>Fast</th><th>Slow</th><th>Difference</th></tr>{comparison}</table>
<h2>Fastest interval and longest intervals</h2>
<p>Times in milliseconds. HLE links use the last observed draw frame before presentation.
Transform measures CPU vertex processing per swap. Longest is the largest
single transform call with its shader hash. Line numbers refer to <a href="run.log">run.log</a>.</p>
{"".join(table + "</table></div>" for table in tables)}</html>"""
    (folder / "frames.html").write_text(page, encoding="utf-8")
    return stats


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument(
        "--frames",
        nargs=2,
        type=int,
        metavar=("FIRST", "LAST"),
        help="print JSON for an inclusive Vulkan frame range without rewriting frames.html",
    )
    args = parser.parse_args()
    try:
        if args.frames:
            print(json.dumps(frame_range(args.folder, *args.frames), indent=2))
        else:
            write(args.folder)
            print(args.folder / "frames.html")
    except (OSError, ValueError) as error:
        parser.error(str(error))
