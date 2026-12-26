# SPDX-License-Identifier: MIT
"""Render an offline compatibility dashboard from the current batch."""

from html import escape
from pathlib import Path
from typing import Any
from urllib.parse import quote

import capture_window
import visual_frames

type Row = dict[str, Any]


def compare_images(folder: Path, old: Row, new: Row, frame: int) -> None:
    """Keep the first changed pair and a thresholded mask with the candidate."""
    panels = []

    def panel(stem: str, label: str, width: int, height: int, bgr: bytearray) -> None:
        bgra = bytearray(width * height * 4)
        for channel in range(3):
            bgra[channel::4] = bgr[channel::3]
        capture_window.save_png(folder / f"{stem}.png", width, height, bytes(bgra))
        panels.append(
            f"<figure><figcaption>{label} &middot; {width} &times; {height}</figcaption>"
            f'<a href="{stem}.png"><img src="{stem}.png" alt="{label}"></a></figure>'
        )

    def pixels(run: Row, label: str) -> tuple[int, int, bytearray]:
        record = next(item for item in run["visual_frames"] if item["frame"] == frame)
        data = visual_frames.pixels_for(run, record)
        width, height = record["width"], record["height"]
        source = escape(record["source"])
        panel(label.lower(), f"{label} ({source})", width, height, data)
        return width, height, data

    width, height, before = pixels(old, "Baseline")
    w, h, after = pixels(new, "Candidate")
    note = "Dimensions differ. Pixel positions cannot be aligned."
    if (width, height) == (w, h):
        delta = old["settings"].get("visual_tolerance", [0, 0])[0]
        mask = bytearray(len(before))
        for i in range(0, len(before), 3):
            if (
                abs(before[i] - after[i]) > delta
                or abs(before[i + 1] - after[i + 1]) > delta
                or abs(before[i + 2] - after[i + 2]) > delta
            ):
                mask[i : i + 3] = b"\x00\x91\xff"
        panel("difference", "Difference", width, height, mask)
        note = f"Orange marks pixels with a channel difference above {delta}."
    (folder / "compare.html").write_text(
        HEAD + f"<header><h1>First changed capture &middot; present {frame}</h1>"
        '<a href="../dashboard.html">Back to runs</a></header>'
        f"<p>{note} Open an image to inspect it at full resolution.</p>"
        f'<div class="comparison">{"".join(panels)}</div></body></html>',
        encoding="utf-8",
    )


def details(run: Row, report: Row) -> Row:
    findings = []
    if "input_release" in run.get("log", {}):
        release = run["log"]["input_release"]
        if release >= 0:
            findings.append(f"Live input after poll {release:,}")
        if run["log"].get("live_pad_overflow"):
            findings.append("Live input filled the recorder. Full recording unavailable.")
    if sample := run.get("thread_sample"):
        findings.append(f"Threads at {sample['reason']} · {sample['status']}")
    gpu = report.get("gpu", {})
    if "guest_started" in run.get("log", {}):
        started = "observed" if run["log"]["guest_started"] else "unconfirmed"
        findings.append(f"Guest start · {started}")
    if run.get("stop_reason") == "deadline" and any(
        marker.startswith("#result ") for marker in run.get("settings", {}).get("checkpoints", [])
    ):
        if not run["log"].get("probe_started"):
            findings.append("Deadline reached without a probe start marker")
        elif check := run["log"].get("last_passed_check"):
            findings.append(f"Last passing probe check · {check}")
    if saved := gpu.get("saved_shots"):
        findings.append(f"Visible samples · {gpu['visible_samples']} / {saved}")
    if draws := gpu.get("hle_submissions", {}).get("draws"):
        findings.append(f"HLE · {draws:,} draws in {gpu['hle_submissions']['frames']} frames")
    if failure := gpu.get("first_refused_draw"):
        findings.append(
            f"Refused draw · {failure['frame']} / {failure['draw']} · {failure['reason']}"
        )
    for hint, row in gpu.get("draw_review", {}).items():
        findings.append(f"Review · {hint} · frame {row['frame']} draw {row['draw']}")
    totals = report.get("audit", {}).get("file_totals", {})
    for operation in ("read", "write"):
        if size := totals.get("user_data_" + operation + "_bytes"):
            findings.append(f"User data · {operation} · {size:,} bytes")
    if costs := report.get("profile", {}).get("frame_ms"):
        findings.append("Frame costs (ms) · " + ", ".join(f"{k} {v:.3f}" for k, v in costs.items()))
    for finding in report["findings"]:
        text = finding["kind"]
        evidence = finding["evidence"]
        if isinstance(evidence, dict) and "eip" in evidence:
            text += f" at {evidence['eip']} · {evidence['location']}"
            if frames := evidence.get("stack", {}).get("frames"):
                text += f" · return 0x{frames[0]['return_address']:08X}"
        elif text == "file observation" and isinstance(evidence, dict):
            text = f"L{evidence['line']} · {evidence['op']} {evidence.get('path', '')}"
            if evidence.get("status"):
                text += f" · {evidence['status']}"
            if "len" in evidence and "info" in evidence:
                text += f" · {evidence['info']} / {evidence['len']} bytes"
        findings.append(text)
    counts = report["trace"].get("counts", {})
    if "media_overlay_update" in counts:
        findings.append(
            f"Overlay · {counts.get('media_present', 0)} presents / "
            f"{counts['media_overlay_update']} updates"
        )
    if "audio_packet_queued" in counts:
        findings.append(
            f"Audio · {counts.get('audio_packet_completed', 0)} completed / "
            f"{counts['audio_packet_queued']} queued"
        )
    return {
        "draw_report": gpu.get("draw_report"),
        "findings": findings,
        "milestones": report["progress"]["milestones"],
        "missing": report["progress"]["first_missing"],
        "shot": run.get("representative_shot"),
        "drops": report["trace"].get("dropped"),
    }


def link(root: Path, path: Path, label: str, *, thumbnail: bool = False) -> str:
    try:
        relative = path.resolve().relative_to(root.resolve())
        if not path.is_file():
            return ""
    except OSError, ValueError, RuntimeError:
        return ""
    url = quote(relative.as_posix())
    content = f'<img loading="lazy" src="{url}" alt="Capture">' if thumbnail else escape(label)
    return f'<a href="{url}">{content}</a>'


def write_shots(folder: Path, run: Row) -> None:
    """Keep long playthroughs browsable without loading every shot in the batch."""
    shots = run.get("shots", [])
    if len(shots) < 2:
        return
    cards = []
    for shot in shots:
        if not shot.get("saved") or not shot.get("path"):
            continue
        image = link(folder, folder / shot["path"], "", thumbnail=True)
        if not image:
            continue
        at = shot["at_seconds"]
        label = f"{int(at // 60)}:{at % 60:06.3f}"
        cards.append(f"<figure>{image}<figcaption>{label}</figcaption></figure>")
    if cards:
        (folder / "shots.html").write_text(
            HEAD
            + f"<header><h1>{escape(run['scenario'])} &middot; Screenshots</h1>"
            + '<a href="../../dashboard.html">Back to runs</a></header>'
            + f"<p>{len(cards)} of {len(shots)} samples available. "
            + "Times show minutes and seconds since launch. Select an image for full size.</p>"
            + '<main class="shots">'
            + "".join(cards)
            + "</main></body></html>",
            encoding="utf-8",
        )


def render_row(folder: Path, attempt: Row) -> str:
    trial = folder / attempt["directory"]
    run = (folder / attempt.get("summary", "")).parent
    links = [link(folder, trial / "runner.txt", "Runner")]
    if "summary" in attempt:
        for name in (
            "summary.json",
            "run.log",
            "diagnosis.json",
            "trace.html",
            "frames.html",
            "shots.html",
            "stall.log",
            "threads.txt",
            "controller.toml",
        ):
            links.append(link(folder, run / name, name))
    info = attempt.get("diagnosis", {})
    if report := info.get("draw_report"):
        links.append(link(folder, run / report, "Inspect draws"))
    shot = info.get("shot")
    preview = link(folder, run / shot, "", thumbnail=True) if shot else ""
    for frame in attempt.get("visual_frames", []):
        preview += link(folder, run / frame, "", thumbnail=True)
    status = attempt["status"]
    color = (
        "ok" if status == "pass" else "bad" if status in {"error", "fail", "different"} else "warn"
    )
    comparison = attempt.get("comparison", {})
    notes = [*info.get("findings", []), *comparison.get("reasons", [])]
    if comparison.get("first_frame") is not None:
        notes.append(f"First observed difference at frame {comparison['first_frame']}")
    if attempt.get("image_comparison"):
        links.append(link(folder, trial / "compare.html", "Compare images"))
    if goal := attempt.get("review_goal"):
        notes.insert(0, f"Check manually for {goal}")
    notes.extend(attempt.get("visual_issues", []))
    if scenes := attempt.get("scenes"):
        notes.extend(f"{s['name']} at frame {s['frame']}" for s in scenes["matched"])
        if missing := scenes.get("first_missing"):
            notes.append(f"Visual checkpoint {scenes['status']} · {missing}")
    if issue := attempt.get("replay_issue"):
        notes.append(issue)
    if issue := attempt.get("present_issue"):
        notes.append(issue)
    if stats := attempt.get("presents"):
        notes.append(
            f"{stats['count']} presents sampled, longest observed gap {stats['gap_seconds']:.2f} s"
        )
        if stats.get("frame_ms"):
            notes.append(
                f"Mean {stats['frame_ms']:.2f} ms ({1000 / stats['frame_ms']:.1f} presents/s)"
            )
    if issue := attempt.get("silent_audio"):
        notes.append(issue)
    if audio := attempt.get("audio"):
        if audio.get("active_seconds") is not None:
            notes.append(f"Audio active {audio['active_seconds']} s, peak {audio['peak_db']} dBFS")
        if audio.get("underruns") is not None:
            notes.append(f"Audio underruns {audio['underruns']}")
        notes.extend(attempt.get("audio_issues", []))
    if "error" in attempt:
        notes.insert(0, attempt["error"])
    if kind := attempt.get("issue_kind"):
        notes.insert(0, kind)
    if changes := comparison.get("changes"):
        if "present_slowdown_percent" in changes:
            notes.append(
                f"Mean present interval increased by {changes['present_slowdown_percent']}%"
            )
        if diff := changes.get("visual"):
            notes.append(
                f"Present {diff['frame']} changed in {len(diff['changed_tiles_xy'])}/64 tiles"
            )
            if "outlier_pixels" in diff:
                notes.append(
                    f"{diff['outlier_pixels']} pixels over tolerance, largest channel change "
                    f"{diff['max_channel_delta']}"
                )
            if bounds := diff.get("bounds_xyxy"):
                notes.append(f"Changed region · {bounds}")
        notes.append(f"Changed fields · {', '.join(changes)}")
    if info.get("drops") is not None:
        notes.append(f"Trace drops · {info['drops']}")
    progress = "".join(
        f"<div><small>L{int(m['line'])}</small> {escape(m['marker'])}</div>"
        for m in info.get("milestones", [])
    )
    if info.get("missing"):
        progress += f'<div class="bad">Missing · {escape(info["missing"])}</div>'
    timing = attempt.get("timing", {}).get("frame")
    times = f"{timing['median']:.2f} / {timing['p95']:.2f}" if timing else "—"
    evidence = "".join(f"<div>{escape(item)}</div>" for item in notes)
    return f"""<tr data-status="{escape(status)}">
<td><strong>{escape(attempt["name"])}</strong> #{attempt["attempt"]}<div>{preview}</div></td>
<td><b class="{color}">{escape(status)}</b> {escape(comparison.get("verdict", ""))}
<div>{escape(attempt.get("outcome", ""))}</div></td>
<td>{progress or "—"}</td><td>{times}</td>
<td>{evidence}<nav>{" ".join(links)}</nav></td></tr>"""


def write(folder: Path, batch: Row) -> None:
    attempts = batch["attempts"]
    cards = {
        "Scenarios": len(batch["scenarios"]),
        "Attempts passed": f"{sum(a['status'] == 'pass' for a in attempts)} / {len(attempts)}",
        "Verified fixes": sum(a.get("comparison", {}).get("verdict") == "fixed" for a in attempts),
        "Mixed results": sum(s["mixed"] for s in batch["scenarios"].values()),
    }
    metrics = "".join(
        f"<section>{key}<strong>{value}</strong></section>" for key, value in cards.items()
    )
    options = "".join(
        f"<option>{escape(s)}</option>" for s in sorted({a["status"] for a in attempts})
    )
    rows = "".join(render_row(folder, a) for a in attempts)
    changes = ""
    for name, group in batch["scenarios"].items():
        if group.get("change") and group["change"] != "uncompared":
            first = group.get("first_frame")
            detail = f" · first observed difference at frame {first}" if first is not None else ""
            changes += (
                f"<li><strong>{escape(name)}</strong> · {escape(group['change'])}{detail}</li>"
            )
    overview = f"<h2>Changes by scenario</h2><ul>{changes}</ul>" if changes else ""
    if omitted := batch.get("omitted_scenarios"):
        skipped = ", ".join(escape(name) for name in omitted)
        overview = f'<p class="warn">Focused run. Omitted {skipped}.</p>' + overview
    (folder / "dashboard.html").write_text(
        HEAD
        + f"""
<header><h1>Compatibility runs</h1><a href="batch.json">Batch JSON</a></header>
<aside>{metrics}</aside>
{overview}
<form onsubmit="return false">
<input type="search" aria-label="Search runs" placeholder="Search runs">
<select aria-label="Status"><option value="">All statuses</option>{options}</select>
<output></output></form>
<main><table><thead><tr><th>Scenario</th><th>Result</th><th>Progress</th>
<th>Median / p95<br>frame time, ms</th><th>Evidence</th></tr></thead>
<tbody>{rows}</tbody></table></main>"""
        + FILTER,
        encoding="utf-8",
    )


HEAD = """<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cxbx compatibility runs</title>
<style>
*{box-sizing:border-box}body{margin:4vw auto;padding:0 3vw;max-width:1480px;
background:#111822;color:#e4edf5;font:15px/1.55 system-ui}
header,aside,form,nav{display:flex;align-items:center;gap:14px;flex-wrap:wrap}
header{justify-content:space-between}h1{font-size:clamp(23px,3vw,34px)}
section,input,select{background:#1a2736;border:1px solid #334358;border-radius:8px;
color:inherit;padding:10px 15px;font:inherit}section{flex:1;min-width:145px;color:#b1c3d6}
section strong{display:block;color:white;font-size:26px;font-variant-numeric:tabular-nums}
form{margin:24px 0}main{overflow:auto}table{width:100%;border-collapse:collapse}
th,td{text-align:left;vertical-align:top;padding:14px;border-bottom:1px solid #334358}
th{white-space:nowrap}td{min-width:140px;max-width:380px;overflow-wrap:anywhere}
th,small,output{color:#a7bbcf}small{font-family:monospace}
a{color:#88ceff;text-underline-offset:3px}nav{gap:4px 12px;font-size:13px;margin-top:8px}
img{width:142px;max-height:105px;object-fit:contain;margin-top:8px;border-radius:5px}
.comparison{display:flex;gap:14px;flex-wrap:wrap}
.comparison figure{flex:1;min-width:min(300px,100%);margin:0}
.comparison img{width:100%;max-height:none;image-rendering:pixelated}
.shots{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(320px,100%),1fr));gap:16px}
.shots figure{margin:0;font-variant-numeric:tabular-nums;color:#b1c3d6}
.shots img{display:block;width:100%;height:auto;max-height:none;aspect-ratio:4/3;background:#080e15}
.ok{color:#67e7bc}.bad{color:#ff998b}.warn{color:#fdd080}
</style><body>"""

FILTER = """<script>
const form=document.querySelector('form'), rows=document.querySelectorAll('tbody tr');
function update(){
 const [search,status,count]=form.elements;
 let shown=0;
 for(const row of rows){
   row.hidden=(status.value && row.dataset.status!==status.value) ||
     !row.textContent.toLowerCase().includes(search.value.trim().toLowerCase());
   if(!row.hidden) shown++;
 }
 count.value=shown+' of '+rows.length+' attempts';
}
form.addEventListener('input',update);update();
</script></body></html>"""
