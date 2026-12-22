# SPDX-License-Identifier: MIT
"""Walk saved frame links and report direct-call stack candidates separately."""

import hashlib
import re
from pathlib import Path
from typing import Any

from xbe_metadata import Image

type Row = dict[str, Any]
HEX = r"(0x[0-9A-Fa-f]{1,8})"
REGISTERS = re.compile("ESP=" + HEX + " EBP=" + HEX)
CHAIN = re.compile(r"chain\[(\d+)\] ebp=" + HEX + " next=" + HEX + " ret=" + HEX)
SLOT = re.compile(r"stack\[(\d+)\] " + HEX + " = guest")
WORDS = re.compile(r"stack(\+12)?: (.*)")


def code(image: Image, address: int, size: int) -> bytes:
    for s in image.regions:
        if s.executable and not s.name.lower().startswith((".data", ".rdata")):
            offset = address - s.address
            if 0 <= offset <= min(s.stored, s.length) - size:
                return image.raw[s.offset + offset : s.offset + offset + size]
    return b""


def direct_target(image: Image, ret: int) -> int | None:
    instruction = code(image, ret - 5, 5)
    if not instruction.startswith(b"\xe8"):
        return None
    target = (ret + int.from_bytes(instruction[1:], "little", signed=True)) & 0xFFFFFFFF
    return target if code(image, target, 1) else None


def unwind(entries: list[str], eip: int, path: Path | None, digest: str | None) -> Row:
    words: dict[int, int] = {}
    links: dict[int, tuple[int, int]] = {}
    esp = ebp = 0
    captured = b""
    for entry in entries:
        if m := REGISTERS.match(entry):
            esp, ebp = int(m[1], 16), int(m[2], 16)
        elif m := CHAIN.match(entry):
            if int(m[1]) == len(links):
                links[int(m[2], 16)] = (int(m[3], 16), int(m[4], 16))
        elif m := WORDS.match(entry):
            start = 12 if m[1] else 0
            for index, value in enumerate(re.findall(HEX, m[2])[: 8 if start else 12], start):
                words[index] = int(value, 16)
        elif m := SLOT.match(entry):
            if int(m[1]) < 256:
                words[int(m[1])] = int(m[2], 16)
        elif entry.startswith("bytes:"):
            captured = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]{2})\b", entry)[:8])
    image = None
    identity = "no image"
    if path:
        image = Image(path)
        if digest:
            if hashlib.sha256(image.raw).hexdigest() != digest:
                raise ValueError("stack image hash differs from run")
            identity = "sha256"
        elif len(captured) == 8 and code(image, eip, len(captured)) == captured:
            identity = "fault bytes only"
        else:
            raise ValueError("stack image requires a matching hash or eight matching fault bytes")
    frames: list[Row] = []
    used = set()
    stop = "frame limit"
    for _ in range(24):
        if not esp or ebp < esp or ebp & 3 or ebp > 0xFFFFFFF8 or ebp - esp > 0x1000000:
            stop = "invalid frame pointer"
            break
        slot = (ebp - esp) // 4
        if ebp in links:
            next_frame, ret = links[ebp]
        elif slot in words and slot + 1 in words and slot < 19:
            next_frame, ret = words[slot], words[slot + 1]
        else:
            stop = "uncaptured frame"
            break
        if not ret:
            stop = "end of stack"
            break
        frames.append(
            dict(ebp=ebp, return_address=ret, target=direct_target(image, ret) if image else None)
        )
        used.add(slot + 1)
        if next_frame <= ebp + 4:
            stop = "non-advancing frame pointer"
            break
        ebp = next_frame
    candidates = []
    if image:
        for index, ret in sorted(words.items()):
            if index not in used and (target := direct_target(image, ret)) is not None:
                candidates.append(dict(slot=index, return_address=ret, target=target))
                if len(candidates) >= 24:
                    break
    return dict(identity=identity, frames=frames, stop=stop, scan_candidates=candidates)
