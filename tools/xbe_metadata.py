# SPDX-License-Identifier: MIT
"""Bounded file-backed XBE sections and static kernel imports."""

import struct
from dataclasses import dataclass
from pathlib import Path

import xiso_extract

LIMIT = 128 * 1024 * 1024
THUNK_MASKS = (0x5B6D40B6, 0xEFB1F152)  # core/xbe.h, retail and debug


def read_image(path: Path) -> bytes:
    """Read an XBE or the root default.xbe without extracting a disc tree."""
    with path.open("rb") as stream:
        size = path.stat().st_size
        if path.suffix.lower() == ".iso":
            try:
                base = xiso_extract.find_base(stream)
            except SystemExit as error:
                raise ValueError(str(error)) from error
            stream.seek(base + 32 * xiso_extract.SECTOR + 20)
            header = stream.read(8)
            if len(header) != 8:
                raise ValueError("short volume descriptor")
            sector, length = struct.unpack("<II", header)
            if not 0 < length <= 16 * 1024 * 1024:
                raise ValueError("invalid root directory size")
            stream.seek(base + sector * xiso_extract.SECTOR)
            block = stream.read(length)
            if len(block) != length:
                raise ValueError("truncated root directory")
            pending = [0]
            seen: set[int] = set()
            while pending:
                pos = pending.pop()
                if pos in seen or pos + 14 > length:
                    raise ValueError("invalid root directory entry")
                seen.add(pos)
                left, right, sector, size, attr, n = struct.unpack_from("<HHIIBB", block, pos)
                if pos + 14 + n > length:
                    raise ValueError("truncated directory name")
                if not attr & 16 and block[pos + 14 : pos + 14 + n].lower() == b"default.xbe":
                    stream.seek(base + sector * xiso_extract.SECTOR)
                    break
                pending.extend(4 * i for i in (left, right) if i not in (0, 65535))
            else:
                raise ValueError("missing root default.xbe")
        if not 0x16C <= size <= LIMIT:
            raise ValueError("invalid or oversized XBE")
        data = stream.read(size)
        if len(data) != size or data[:4] != b"XBEH":
            raise ValueError("truncated or invalid XBE")
        return data


@dataclass(frozen=True)
class Section:
    name: str
    address: int
    length: int
    offset: int
    stored: int
    executable: bool


class Image:
    base: int
    size: int

    def __init__(self, path: Path) -> None:
        self.path = path
        d = self.raw = read_image(path)
        self.base, headers, self.size = struct.unpack_from("<III", d, 0x104)
        count, table = struct.unpack_from("<II", d, 0x11C)
        self.kernel_thunk = int.from_bytes(d[0x158:0x15C], "little")
        if not (
            0x16C <= headers <= len(d)
            and headers <= self.size <= LIMIT
            and self.base + self.size <= 2**32
        ):
            raise ValueError("invalid image dimensions")
        if count > 4096 or not 0 <= table - self.base <= headers - count * 56:
            raise ValueError("invalid section table")
        self.regions: list[Section] = []
        for i in range(count):
            flags, va, length, offset, stored, name = struct.unpack_from(
                "<6I", d, table - self.base + 56 * i
            )
            if not 0 <= va - self.base <= self.size - length or offset + stored > len(d):
                raise ValueError("section outside image")
            start = name - self.base
            if not 0 <= start < headers:
                raise ValueError("invalid section name")
            end = d.find(b"\0", start, min(headers, start + 256))
            if end < 0:
                raise ValueError("unterminated section name")
            self.regions.append(
                Section(
                    d[start:end].decode("ascii", "replace"),
                    va,
                    length,
                    offset,
                    stored,
                    bool(flags & 4),
                )
            )

    def mapped(self) -> bytes:
        image = bytearray(self.size)
        for s in self.regions:
            pos = s.address - self.base
            n = min(s.stored, s.length)
            image[pos : pos + n] = self.raw[s.offset : s.offset + n]
        return bytes(image)

    def imports(self) -> list[int] | None:
        for mask in THUNK_MASKS:
            for section in self.regions:
                delta = (self.kernel_thunk ^ mask) - section.address
                n = min(section.length, section.stored)
                if not 0 <= delta < n:
                    continue
                entries: set[int] = set()
                for off in range(delta, min(n - 3, delta + 4096 * 4), 4):
                    value = struct.unpack_from("<I", self.raw, section.offset + off)[0]
                    if not value:
                        return sorted(entries)
                    if not 0x80000001 <= value <= 0x8000016E:
                        raise ValueError("invalid import ordinal")
                    entries.add(value & 0x7FFFFFFF)
                raise ValueError("unterminated kernel imports")
        return None
