#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Find ordered visual checkpoints in verified presenter frames from a saved title run."""

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path
from typing import Any

import compare_runs
import visual_frames

type Row = dict[str, Any]


def integers(value: object, size: int) -> bool:
    return isinstance(value, list) and len(value) == size and all(type(n) is int for n in value)


def load(path: Path) -> Row:
    data = tomllib.loads(path.read_text(encoding="utf-8-sig"))
    if (
        set(data) != {"title_id", "size", "source", "scene"}
        or not isinstance(data["title_id"], str)
        or not re.fullmatch("[0-9A-F]{8}", data["title_id"])
        or not integers(data["size"], 2)
        or not all(1 <= n <= 4096 for n in data["size"])
        or not isinstance(data["source"], str)
        or not data["source"].strip()
        or not isinstance(data["scene"], list)
        or not 1 <= len(data["scene"]) <= 64
    ):
        raise ValueError("expected title_id, size, source and 1..64 [[scene]] entries")
    w, h = data["size"]
    names = set()
    for scene in data["scene"]:
        if not isinstance(scene, dict) or set(scene) - {"name", "frames", "samples", "delta"}:
            raise ValueError("invalid scene option")
        name, bounds = scene.get("name"), scene.get("frames")
        samples, delta = scene.get("samples"), scene.get("delta", 0)
        if (
            not isinstance(name, str)
            or not name.strip()
            or name in names
            or not isinstance(bounds, list)
            or not integers(bounds, 2)
            or not 0 <= bounds[0] <= bounds[1] <= 0xFFFFFFFF
            or type(delta) is not int
            or not 0 <= delta < 255
            or not isinstance(samples, list)
            or not 1 <= len(samples) <= 256
            or not all(
                integers(p, 3) and 0 <= p[0] < w and 0 <= p[1] < h and 0 <= p[2] <= 0xFFFFFF
                for p in samples
            )
        ):
            raise ValueError("expected unique scene name, frame range and [x, y, RGB] samples")
        names.add(name)
    return data


def check(spec: Row, run: Row) -> Row:
    if run.get("title_id") != spec["title_id"]:
        raise ValueError("title ID differs from the reference")
    if not run.get("settings", {}).get("visual_frames"):
        raise ValueError("no presenter frames requested")
    frames = run["settings"]["visual_frames"]
    visual_frames.validate(frames)
    if [r.get("frame") for r in run.get("visual_frames", [])] != frames:
        raise ValueError("incomplete or unordered presenter frame list")
    width, height = spec["size"]
    result: Row = {"source": spec["source"], "matched": [], "status": "inconclusive"}
    previous = -1
    for scene in spec["scene"]:
        first, last = scene["frames"]
        result["first_missing"] = scene["name"]
        selected = [
            r for r in run["visual_frames"] if first <= r["frame"] <= last and r["frame"] > previous
        ]
        if not selected:
            result["reason"] = "no later sample in the requested interval"
            return result
        closest = None
        missing = False
        for record in selected:
            if (
                record.get("error")
                or record.get("source") not in ("target", "upload")
                or (record.get("width"), record.get("height")) != (width, height)
            ):
                missing = True
                continue
            pixels = visual_frames.pixels_for(run, record)
            worst = 0
            for x, y, rgb in scene["samples"]:
                pos = (width * y + x) * 3
                for c in range(3):
                    worst = max(worst, abs(pixels[pos + c] - ((rgb >> (8 * c)) & 255)))
            if worst <= scene.get("delta", 0):
                previous = record["frame"]
                result["matched"].append(
                    {"name": scene["name"], "frame": previous, "max_delta": worst}
                )
                break
            if closest is None or worst < closest["max_delta"]:
                closest = {"frame": record["frame"], "max_delta": worst}
        else:
            result.update(status="inconclusive" if missing else "different", closest=closest)
            return result
    result.update(status="match", first_missing=None)
    return result


def sample(run: Row, frame: int, points: list[list[int]]) -> str:
    record = next((r for r in run.get("visual_frames", []) if r.get("frame") == frame), None)
    if not record or record.get("error") or record.get("source") not in ("target", "upload"):
        raise ValueError(f"unavailable presenter frame {frame}")
    width, height = record["width"], record["height"]
    pixels = visual_frames.pixels_for(run, record)
    values = []
    for x, y in points:
        if not (0 <= x < width and 0 <= y < height):
            raise ValueError(f"point outside {width}x{height} frame")
        offset = (y * width + x) * 3
        rgb = int.from_bytes(pixels[offset : offset + 3], "little")
        values.append(f"[{x}, {y}, 0x{rgb:06X}]")
    return "samples = [" + ", ".join(values) + "]"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, nargs="?")
    parser.add_argument("run", type=Path, help="saved run directory or summary.json")
    parser.add_argument("--sample", type=int, metavar="FRAME", help="read RGB samples for a scene")
    parser.add_argument("--point", nargs=2, action="append", type=int, metavar=("X", "Y"))
    args = parser.parse_args()
    try:
        if args.sample is not None or args.point:
            if args.reference or args.sample is None or not args.point or len(args.point) > 256:
                parser.error("use RUN --sample FRAME with 1..256 --point X Y pairs")
            print(sample(compare_runs.load(args.run), args.sample, args.point))
            return 0
        if not args.reference:
            parser.error("supply a reference file and a saved run")
        result = check(load(args.reference), compare_runs.load(args.run))
        print(json.dumps(result, indent=2))
        return {"match": 0, "different": 1, "inconclusive": 2}[result["status"]]
    except (OSError, KeyError, TypeError, ValueError, AttributeError) as error:
        print(f"check_scenes: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
