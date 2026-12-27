# SPDX-License-Identifier: MIT
"""Verify top-down BGRA captures from the presenter, independent of desktop pixels."""

import hashlib
import shutil
import struct
from pathlib import Path
from typing import Any

type Row = dict[str, Any]


def validate(frames: object) -> None:
    if (
        not isinstance(frames, list)
        or not 1 <= len(frames) <= 64
        or any(type(n) is not int or not 0 <= n <= 0xFFFFFFFF for n in frames)
        or frames != sorted(set(frames))
    ):
        raise ValueError("visual_frames requires 1..64 increasing, nonnegative frame numbers")


def validate_tolerance(value: object) -> None:
    if (
        not isinstance(value, list)
        or len(value) != 2
        or any(type(n) is not int for n in value)
        or not 0 <= value[0] < 255
        or not 0 <= value[1] < 4096 * 4096
    ):
        raise ValueError(
            "visual_tolerance requires [per-channel delta 0..254, outlier pixels >= 0]"
        )


def read_pixels(path: Path) -> tuple[int, int, bytearray]:
    with path.open("rb") as stream:
        header = stream.read(54)
        if len(header) != 54 or header[:2] != b"BM":
            raise ValueError("missing BMP header")
        offset, size, width, height, planes, depth, codec = struct.unpack_from(
            "<IIiiHHI", header, 10
        )
        if (
            (offset, size, planes, depth, codec) != (54, 40, 1, 32, 0)
            or not 1 <= width <= 4096
            or not 1 <= -height <= 4096
        ):
            raise ValueError("expected top-down BGRA32")
        height = -height
        length = width * height * 4
        pixels = bytearray(stream.read(length + 1))
        if len(pixels) != length or struct.unpack_from("<I", header, 2)[0] != length + 54:
            raise ValueError("unexpected BMP length")
    # Alpha has no effect on the presented image.
    del pixels[3::4]
    return width, height, pixels


def fingerprint(path: Path) -> Row:
    """Hash all visible color bytes and locate changes on an 8 by 8 grid."""
    width, height, pixels = read_pixels(path)
    stride = width * 3
    tiles = []
    for y in range(8):
        for x in range(8):
            tile = hashlib.sha256()
            for line in range(height * y // 8, height * (y + 1) // 8):
                start = line * stride
                tile.update(pixels[start + width * x // 8 * 3 : start + width * (x + 1) // 8 * 3])
            tiles.append(tile.hexdigest()[:16])
    return {
        "width": width,
        "height": height,
        "sha256": hashlib.sha256(pixels).hexdigest(),
        "solid": pixels.count(pixels[:3]) == width * height,
        "mean_rgb": sum(pixels) // len(pixels),
        "tiles": tiles,
    }


def collect(folder: Path, temp: Path, frames: list[int], sources: Row) -> list[Row]:
    records: list[Row] = []
    for frame in frames:
        record: Row = {"frame": frame, "source": sources.get(str(frame))}
        records.append(record)
        if not record["source"]:
            record["error"] = "missing present"
            continue
        name = f"cxbx_visual_{frame}.bmp"
        target = folder / "frames" / name
        try:
            evidence = fingerprint(temp / name)
            shutil.copyfile(temp / name, target)
            record.update(evidence, path=target.relative_to(folder).as_posix())
        except (OSError, ValueError) as exc:
            record["error"] = str(exc)
    return records


def verify(folder: Path, run: Row) -> None:
    """Recheck saved evidence without following paths supplied in the summary."""
    frames = run.get("settings", {}).get("visual_frames")
    if frames is None:
        return
    validate(frames)
    if "visual_tolerance" in run["settings"]:
        validate_tolerance(run["settings"]["visual_tolerance"])
    run["_frame_directory"] = str(folder.resolve() / "frames")
    for record in run.get("visual_frames", []):
        frame = record.get("frame")
        if type(frame) is not int or frame not in frames or record.get("error"):
            record["error"] = "invalid or missing frame"
            continue
        path = f"frames/cxbx_visual_{frame}.bmp"
        try:
            actual = fingerprint(folder / path)
            # Derive the new metric from the verified bitmap for older summaries too.
            record["mean_rgb"] = actual["mean_rgb"]
            if record.get("path") != path or any(record.get(k) != v for k, v in actual.items()):
                record["error"] = "visual evidence changed"
        except (OSError, ValueError) as exc:
            record["error"] = str(exc)


def issues(run: Row, *, allow_solid: bool = False) -> list[str]:
    requested = run.get("settings", {}).get("visual_frames")
    if requested is None:
        return []
    validate(requested)
    evidence = run.get("visual_frames", [])
    if [r.get("frame") for r in evidence] != requested:
        return ["incomplete visual frame selection"]
    reasons = []
    for r in evidence:
        if r.get("error") or not r.get("sha256") or r.get("source") not in ("target", "upload"):
            reasons.append(f"frame {r['frame']}: missing visual evidence")
        elif not allow_solid and r["solid"]:
            reasons.append(f"frame {r['frame']}: solid color")
        elif run["settings"].get("visual_tolerance", [0, 0])[1] >= r["width"] * r["height"]:
            reasons.append(f"frame {r['frame']}: pixel budget covers the entire image")
    return reasons


def dim_frames(row: Row, run: Row) -> list[int]:
    """Return frames below their configured mean RGB after verifying the capture."""
    if not (limits := row.get("visual_min_mean_rgb")):
        return []
    return [
        item["frame"]
        for item, floor in zip(run["visual_frames"], limits, strict=True)
        if item["mean_rgb"] < floor
    ]


def pixels_for(run: Row, record: Row) -> bytearray:
    path = Path(run["_frame_directory"]) / f"cxbx_visual_{record['frame']}.bmp"
    width, height, pixels = read_pixels(path)
    if (width, height) != (record["width"], record["height"]) or (
        hashlib.sha256(pixels).hexdigest() != record["sha256"]
    ):
        raise ValueError("visual evidence changed during comparison")
    return pixels


def first_change(a: Row, b: Row) -> Row | None:
    delta, budget = a.get("settings", {}).get("visual_tolerance", [0, 0])
    for old, new in zip(a.get("visual_frames", []), b.get("visual_frames", []), strict=True):
        if any(old[key] != new[key] for key in ("sha256", "width", "height", "source")):
            metrics: Row = {}
            if all("_frame_directory" in run for run in (a, b)) and all(
                old[key] == new[key] for key in ("width", "height", "source", "solid")
            ):
                left, right = pixels_for(a, old), pixels_for(b, new)
                outliers = 0
                maximum = 0
                x0, y0, x1, y1 = old["width"], old["height"], -1, -1
                for i in range(0, len(left), 3):
                    error = max(
                        abs(left[i] - right[i]),
                        abs(left[i + 1] - right[i + 1]),
                        abs(left[i + 2] - right[i + 2]),
                    )
                    maximum = max(maximum, error)
                    if error > delta:
                        outliers += 1
                        y, x = divmod(i // 3, old["width"])
                        x0, y0 = min(x0, x), min(y0, y)
                        x1, y1 = max(x1, x), max(y1, y)
                if outliers <= budget:
                    continue
                metrics.update(
                    outlier_pixels=outliers,
                    max_channel_delta=maximum,
                    bounds_xyxy=[x0, y0, x1 + 1, y1 + 1],
                )
            keys = ("sha256", "width", "height", "source", "solid")
            return {
                **metrics,
                "frame": old["frame"],
                "baseline": {k: old[k] for k in keys},
                "candidate": {k: new[k] for k in keys},
                "changed_tiles_xy": [
                    [i % 8, i // 8]
                    for i, (x, y) in enumerate(zip(old["tiles"], new["tiles"], strict=True))
                    if x != y
                ],
            }
    return None


def align(a: Row, b: Row, window: int) -> tuple[list[Row], Row | None]:
    """Match every reference in order, minimizing total displacement without reuse."""
    # State j holds the best prefix ending at candidate j. Only the best
    # strictly earlier prefix can improve a match at the current position.
    candidates = b["visual_frames"]
    paths: dict[int, tuple[int, list[int]]] = {-1: (0, [])}
    mapping: list[Row] = []
    tolerant = any(a["settings"].get("visual_tolerance", []))
    for old in a["visual_frames"]:
        best = None
        next_paths: dict[int, tuple[int, list[int]]] = {}
        for j, new in enumerate(candidates):
            prefix = paths.get(j - 1)
            if prefix is not None and (best is None or prefix < best):
                best = prefix
            distance = abs(old["frame"] - new["frame"])
            if best is None or distance > window:
                continue
            if any(old[k] != new[k] for k in ("width", "height", "source", "solid")):
                continue
            if old["sha256"] != new["sha256"] and (
                not tolerant
                or first_change({**a, "visual_frames": [old]}, {**b, "visual_frames": [new]})
            ):
                continue
            next_paths[j] = best[0] + distance, [*best[1], j]
        if not next_paths:
            return [], {"frame": old["frame"], "reason": "no ordered visual match within window"}
        paths = next_paths
    for old, index in zip(a["visual_frames"], min(paths.values())[1], strict=True):
        frame = candidates[index]["frame"]
        mapping.append(
            {"baseline": old["frame"], "candidate": frame, "offset": frame - old["frame"]}
        )
    return mapping, None
