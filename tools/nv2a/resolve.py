#!/usr/bin/env python3
"""Replay a dumped GPU display triangle from its sampled image and raster vertices."""

from __future__ import annotations

import argparse
import json
import math
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from nv2a.drawreport import read_bmp
from nv2a_capture import OfflinePixelReplay, OfflineSampler, OfflineVertex, PgraphReplayState


def resolve_2x2(data: bytes, width: int, height: int) -> tuple[bytearray, bytearray]:
    """Return the lower nearest integer and mark exact half-integer ties."""
    pitch = width * 8
    result = bytearray(width * height * 4)
    ties = bytearray(len(result))
    for y in range(height):
        for x in range(width):
            start = y * 2 * pitch + x * 8
            for channel in range(3):
                i = start + channel
                total = data[i] + data[i + 4] + data[i + pitch] + data[i + pitch + 4]
                offset = (y * width + x) * 4 + channel
                result[offset] = (total + 1) // 4
                ties[offset] = total % 4 == 2
    return result, ties


def replay_resolve(path: Path) -> dict[str, int | bool]:
    lines = path.read_text(encoding="utf-8").splitlines()

    def fields(prefix: str) -> dict[str, str]:
        matches = [line for line in lines if line.startswith(prefix)]
        if len(matches) != 1:
            raise ValueError(f"expected one {prefix} record")
        return dict(token.split("=", 1) for token in matches[0].split() if "=" in token)

    def require(prefix: str, **values: int) -> None:
        row = fields(prefix)
        if any(int(row[key], 0) != value for key, value in values.items()):
            raise ValueError(f"unsupported {prefix} state")

    require("frame=", count=3, begin_op=5)
    for name in ("alpha ", "depth ", "stencil "):
        require(name, test=0)
    require("blend ", enable=0)
    require("combiner ", control=1, shader_stage_program=1, final_cw0=12, final_cw1=0x1C80)
    require(
        "combiner[0] ", rgb_icw=0x08200000, rgb_ocw=0xC00, alpha_icw=0x14200000, alpha_ocw=0xC00
    )
    surface = fields("surface ")
    width, height = int(surface["clip_w"]), int(surface["clip_h"])
    if not (0 < width <= 4096 and 0 < height <= 4096):
        raise ValueError("invalid resolve dimensions")
    require("surface ", clip_x=0, clip_y=0, pitch_color=width * 4)
    texture = fields("texture[0] ")
    control = int(texture["control0"], 0)
    if (control & 0x40000004) != 0x40000000:
        raise ValueError("unsupported texture control")
    source = read_bmp(path.with_name(path.stem + "_source.bmp"))
    if source is None or not source[1]:
        raise ValueError("invalid source bitmap")
    sw, sh, data = source
    require("texture[0] ", image_rect=(sw << 16) | sh)
    sampler = OfflineSampler(
        data,
        (),
        sw,
        sh,
        sw * 4,
        4,
        0,
        False,
        int(texture["address"], 0),
        ((int(texture["filter"], 0) >> 24) & 15) == 2,
    )
    vertices = []
    for index in range(3):
        row = fields(f"raster_vertex[{index}] ")
        x, y, u, v, rhw = (float(row[k]) for k in ("x", "y", "u", "v", "rhw"))
        if not all(math.isfinite(value) for value in (x, y, u, v, rhw)) or rhw <= 0:
            raise ValueError("invalid raster vertex")
        vertices.append(OfflineVertex(x, y, 0, 1 / rhw, int(row["color"], 0), u, v, rhw))
    state = PgraphReplayState()
    state.registers[0x1E60 // 4] = 1
    state.registers[0xAC0 // 4] = 0x08200000
    state.registers[0x260 // 4] = 0x14200000
    backend = OfflinePixelReplay(b"", {}, {})
    target = backend.memory.ensure(0, width * height * 4)
    ties = None
    if (
        int(texture["filter"], 0) == 0x04074000
        and (sw, sh) == (width * 2, height * 2)
        and [(v.x, v.y, v.texture_u, v.texture_v, v.w) for v in vertices]
        == [(0, 0, 0, 0, 1), (width * 4, 0, 4, 0, 1), (0, height * 4, 0, 4, 1)]
    ):
        averaged, ties = resolve_2x2(data, width, height)
        target.data[:] = averaged
        target.known[:] = bytes([1]) * len(target.data)
    else:
        backend.fill_triangle(
            state, vertices, (0, 1, 2), target, None, width * 4, 0, width, height, 0, sampler
        )
    # Dumped bitmaps force alpha opaque. The reference is opened only after rendering.
    target.data[3::4] = bytes([255]) * (width * height)
    reference = read_bmp(path.with_suffix(".bmp"))
    if reference is None or reference[:2] != (width, height):
        raise ValueError("invalid destination bitmap")
    expected = reference[2]
    known_pixels = sum(target.known[::4])
    # Keep the byte-for-byte result strict. Separately count values outside
    # both nearest integers when the exact mean lies halfway between them.
    outside_rounding = sum(
        actual != wanted and (ties is None or not ties[i] or actual + 1 != wanted)
        for i, (actual, wanted) in enumerate(zip(target.data, expected, strict=True))
    )
    return {
        "frame": int(fields("frame=")["frame"]),
        "width": width,
        "height": height,
        "known_pixels": known_pixels,
        "different_pixels": sum(
            target.data[i : i + 4] != expected[i : i + 4] for i in range(0, len(expected), 4)
        ),
        "actual_crc32": zlib.crc32(target.data),
        "expected_crc32": zlib.crc32(expected),
        "max_channel_delta": max(abs(a - b) for a, b in zip(target.data, expected, strict=True)),
        "channels_outside_rounding": outside_rounding,
        "match": known_pixels == width * height and target.data == expected,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("state", type=Path, nargs="+", help="draw state .txt files")
    args = parser.parse_args()
    try:
        results = [replay_resolve(path) for path in args.state]
    except (OSError, KeyError, ValueError, OverflowError) as error:
        print(f"Invalid resolve dump: {error}", file=sys.stderr)
        return 2
    print(json.dumps(results, indent=2))
    return 0 if all(row["match"] for row in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
