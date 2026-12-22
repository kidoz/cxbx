#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inspect one frame of an HLE draw trace in a saved title run."""

import argparse
import re
from collections.abc import Iterator
from functools import lru_cache
from html import escape
from pathlib import Path
from typing import Any

import compat_dashboard

type Row = dict[str, Any]
DRAW = re.compile(
    r"DRAW\| frame=(\d{1,10}) draw=(\d{1,10}) (\w{1,64}) "
    r"prim=(\d{1,10}) count=(\d{1,10})\b"
)
STATE = re.compile(r"\b(\w+)=(\S+)")
GROUPS = {"blend": 4, "alpha": 3, "z": 3, "stencil": 8}
MAX_ROWS = 4096


def parse(line: str, m: re.Match[str]) -> Row:
    row: Row = dict(frame=int(m[1]), draw=int(m[2]), api=m[3], prim=int(m[4]), count=int(m[5]))
    row.update(_state(line[m.end() : 512]))
    return row


@lru_cache(maxsize=4096)
def _state(tail: str) -> Row:
    # Many successive draws reuse a pipeline. Cache only the bounded state
    # suffix, never the frame, draw number, or occurrence count.
    row: Row = {}
    fields = dict(STATE.findall(tail))
    for key in ("vs_hash", "bc"):
        if re.fullmatch(r"[a-fA-F0-9]{8}", fields.get(key, "")):
            row[key] = fields[key].upper()
    for key in ("op", "arg1", "yuv", "cw", "cull", "tex0", "guest0", "psh", "vsh"):
        if re.fullmatch(r"(?:0x[a-fA-F0-9]{1,8}|[0-9]{1,10})", fields.get(key, "")):
            row[key] = int(fields[key], 16 if fields[key].startswith("0x") else 10)
    for key, n in GROUPS.items():
        parts = fields.get(key, "").split("/")
        if len(parts) == n and all(re.fullmatch(r"[0-9]{1,10}", v) for v in parts):
            row[key] = list(map(int, parts))
    if fields.get("stencil") in ("0", "1"):
        row["stencil"] = [int(fields["stencil"])]
    row["skipped"] = " SKIPPED" in tail
    return row


def observations(draw: Row) -> Iterator[str]:
    """These states can be intentional, especially in mask and depth passes."""
    if draw["skipped"]:
        yield "skipped by request"
    if draw.get("cw") == 0:
        yield "color writes disabled"
    if draw.get("alpha", [])[:2] == [1, 1]:
        yield "alpha test rejects all pixels"
    if draw.get("guest0") and draw.get("tex0") == 0 and not draw.get("yuv"):
        yield "guest texture without a host binding"
    if draw.get("blend", [])[:3] == [1, 1, 16] and draw.get("stencil", [None])[0] == 0:
        yield "destination multiplied by constant alpha without stencil"


def signature(draw: Row) -> Row:
    """Compare bindings by presence. Runtime addresses vary across processes."""
    return {k: (bool(v) if k in {"tex0", "guest0", "psh", "vsh"} else v) for k, v in draw.items()}


def write(folder: Path, frame: int) -> Path:
    if not 0 <= frame <= 0xFFFFFFFF:
        raise ValueError("invalid frame")
    rows: list[str] = []
    prefix = f"DRAW| frame={frame} "
    truncated = False
    with (folder / "run.log").open(encoding="utf-8", errors="replace") as stream:
        for index, line in enumerate(stream, 1):
            if not line.startswith(prefix) or not (m := DRAW.match(line)):
                continue
            if len(rows) >= MAX_ROWS:
                truncated = True
                break
            draw = parse(line, m)
            n = draw["draw"]
            texture = folder / "textures" / f"f{frame:05d}_d{n:04d}.bmp"
            preview = compat_dashboard.link(folder, texture, "", thumbnail=True)
            notes = ", ".join(observations(draw))
            cells = [
                f"{n} · L{index}",
                f"{draw['api']} {draw['prim']} · {draw['count']}",
                draw.get("vs_hash", "—"),
                *(
                    str(draw.get(k, "—"))
                    for k in ("blend", "bc", "z", "alpha", "cw", "cull", "stencil")
                ),
                " ".join(
                    f"{key}={draw[key]:08X}"
                    for key in ("tex0", "guest0", "op", "arg1", "psh", "vsh")
                    if key in draw
                ),
                notes,
            ]
            body = "".join(f"<td>{escape(v)}</td>" for v in cells)
            rows.append(f'<tr data-review="{int(bool(notes))}">{body}<td>{preview}</td></tr>')
    if not rows:
        raise ValueError(f"no HLE draw records for frame {frame}")
    output = folder / f"draws-{frame}.html"
    count = f"First {MAX_ROWS} submissions shown" if truncated else f"{len(rows)} submissions"
    head = compat_dashboard.HEAD.replace("Cxbx compatibility runs", "HLE draw inspector")
    output.write_text(
        head
        + f"""
<h1>Frame {frame} · HLE submissions</h1>
<p>{count}. Review hints describe state that may be intentional.</p>
<p>Blend lists enable, source, destination and operation. Depth lists enable, write and comparison.
Alpha lists enable, comparison and reference. Stencil lists enable, comparison, reference,
read mask, write mask, fail, depth fail and pass.</p>
<p>To capture a texture on the next run, set <code>CXBX_D3D_DUMP_BOUND_TEXTURE={frame}:N</code>
with the draw number in place of N.</p>
<label>Filter <input type="search" placeholder="Shader, API or state"></label>
<label><input type="checkbox"> Only review hints</label>
<main><table><thead><tr><th>Draw · line</th><th>API · primitive, count</th><th>Vertex hash</th>
<th>Blend</th><th>Constant</th><th>Depth</th><th>Alpha</th><th>Write mask</th><th>Cull</th>
<th>Stencil</th><th>Bindings</th><th>Review</th><th>Texture</th></tr></thead>
<tbody>"""
        + "".join(rows)
        + """</tbody></table></main>
<script>
const [search,review]=document.querySelectorAll('input');
document.addEventListener('input',()=>{
 for(const r of document.querySelectorAll('tbody tr')){
   r.hidden=(review.checked && r.dataset.review==='0') ||
    !r.textContent.toLowerCase().includes(search.value.trim().toLowerCase());
 }
});
</script></body></html>""",
        encoding="utf-8",
    )
    return output


def attach(folder: Path, gpu: Row) -> None:
    """Choose one frame for the dashboard without changing the attempt verdict."""
    focus = gpu.get("first_refused_draw") or next(iter(gpu.get("draw_review", {}).values()), None)
    if focus:
        frame = focus["frame"]
    elif gpu.get("bound_textures") and (
        m := re.fullmatch(r"textures/f(\d{5,10})_d\d{4,10}\.bmp", gpu["bound_textures"][0])
    ):
        frame = int(m[1])
    else:
        return
    try:
        gpu["draw_report"] = write(folder, frame).name
    except (ValueError, OSError) as exc:
        gpu["draw_report_error"] = str(exc)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("folder", type=Path)
    ap.add_argument("frame", type=int)
    args = ap.parse_args()
    try:
        print(write(args.folder, args.frame))
    except (OSError, ValueError) as error:
        ap.error(str(error))


if __name__ == "__main__":
    main()
