#!/usr/bin/env python3
"""Validate and replay a CXBX NV2A pushbuffer capture bundle."""

from __future__ import annotations

import argparse
import json
import math
import struct
import sys
import zlib
from dataclasses import dataclass, field
from functools import lru_cache
from itertools import zip_longest
from pathlib import Path

MAGIC = b"CXNVCAP\0"
VERSION = 2
SUPPORTED_VERSIONS = frozenset((1, VERSION))
ENDIAN_MARKER = 0x01020304
HEADER = struct.Struct("<8sIIIIQ")
RECORD_HEADER = struct.Struct("<II")

PUSH_RUN = 1
PUSH_WORD = 2
METHOD = 3
MEMORY = 4
SCANOUT = 5
FINISH = 6
RAMIN = 7
PGRAPH_STATE = 8

NV_CLASS_KELVIN = 0x97
NV097_SET_FLIP_STALL = 0x0130
NV097_SET_SURFACE_CLIP_HORIZONTAL = 0x0200
NV097_SET_SURFACE_CLIP_VERTICAL = 0x0204
NV097_SET_SURFACE_FORMAT = 0x0208
NV097_SET_SURFACE_PITCH = 0x020C
NV097_SET_SURFACE_COLOR_OFFSET = 0x0210
NV097_SET_SURFACE_ZETA_OFFSET = 0x0214
NV097_SET_CONTEXT_DMA_COLOR = 0x0194
NV097_SET_CONTEXT_DMA_ZETA = 0x0198
NV097_SET_CONTEXT_DMA_VERTEX = 0x019C
NV097_SET_CONTEXT_DMA_A = 0x1A60
NV097_SET_CONTEXT_DMA_B = 0x1A64
NV097_SET_BEGIN_END = 0x17FC
NV097_ARRAY_ELEMENT16 = 0x1800
NV097_ARRAY_ELEMENT32 = 0x1808
NV097_DRAW_ARRAYS = 0x1810
NV097_INLINE_ARRAY = 0x1818
NV097_SET_VERTEX4F = 0x1518
NV097_SET_VERTEX_DATA2F_M = 0x1880
NV097_SET_VERTEX_DATA4UB = 0x1940
NV097_SET_VERTEX_DATA4F_M = 0x1A00
NV097_SET_VERTEX_DATA_ARRAY_OFFSET = 0x1720
NV097_SET_VERTEX_DATA_ARRAY_FORMAT = 0x1760
NV097_SET_TEXTURE_OFFSET = 0x1B00
NV097_SET_TEXTURE_FORMAT = 0x1B04
NV097_SET_TEXTURE_ADDRESS = 0x1B08
NV097_SET_TEXTURE_CONTROL0 = 0x1B0C
NV097_SET_TEXTURE_CONTROL1 = 0x1B10
NV097_SET_TEXTURE_FILTER = 0x1B14
NV097_SET_TEXTURE_IMAGE_RECT = 0x1B1C
NV097_SET_TEXTURE_PALETTE = 0x1B20
NV097_SET_TRANSFORM_PROGRAM = 0x0B00
NV097_SET_TRANSFORM_CONSTANT = 0x0B80
NV097_SET_TRANSFORM_EXECUTION_MODE = 0x1E94
NV097_SET_TRANSFORM_PROGRAM_LOAD = 0x1E9C
NV097_SET_TRANSFORM_PROGRAM_START = 0x1EA0
NV097_SET_TRANSFORM_CONSTANT_LOAD = 0x1EA4
NV097_SET_SHADER_STAGE_PROGRAM = 0x1E70
NV097_SET_ZSTENCIL_CLEAR_VALUE = 0x1D8C
NV097_SET_COLOR_CLEAR_VALUE = 0x1D90
NV097_CLEAR_SURFACE = 0x1D94
NV097_SET_CLEAR_RECT_HORIZONTAL = 0x1D98
NV097_SET_CLEAR_RECT_VERTICAL = 0x1D9C

PGRAPH_REGISTER_COUNT = 0x2000 // 4
PGRAPH_VERTEX_ATTRIBUTE_COUNT = 16
PGRAPH_VERTEX_PROGRAM_WORDS = 136 * 4
PGRAPH_TRANSFORM_CONSTANT_WORDS = 192 * 4
PGRAPH_ELEMENT_INDEX_CAPACITY = 16384
PGRAPH_INLINE_WORD_CAPACITY = 65536

VP_FIELDS = {
    "ilu": (1, 25, 3),
    "mac": (1, 21, 4),
    "constant": (1, 13, 8),
    "vertex": (1, 9, 4),
    "a_negate": (1, 8, 1),
    "a_swizzle_x": (1, 6, 2),
    "a_swizzle_y": (1, 4, 2),
    "a_swizzle_z": (1, 2, 2),
    "a_swizzle_w": (1, 0, 2),
    "a_register": (2, 28, 4),
    "a_mux": (2, 26, 2),
    "b_negate": (2, 25, 1),
    "b_swizzle_x": (2, 23, 2),
    "b_swizzle_y": (2, 21, 2),
    "b_swizzle_z": (2, 19, 2),
    "b_swizzle_w": (2, 17, 2),
    "b_register": (2, 13, 4),
    "b_mux": (2, 11, 2),
    "c_negate": (2, 10, 1),
    "c_swizzle_x": (2, 8, 2),
    "c_swizzle_y": (2, 6, 2),
    "c_swizzle_z": (2, 4, 2),
    "c_swizzle_w": (2, 2, 2),
    "c_register_high": (2, 0, 2),
    "c_register_low": (3, 30, 2),
    "c_mux": (3, 28, 2),
    "mac_mask": (3, 24, 4),
    "output_register": (3, 20, 4),
    "ilu_mask": (3, 16, 4),
    "output_mask": (3, 12, 4),
    "output_bank": (3, 11, 1),
    "output_address": (3, 3, 8),
    "output_mux": (3, 2, 1),
    "relative": (3, 1, 1),
    "final": (3, 0, 1),
}

VP_SUPPORTED_MAC_OPS = frozenset((0, 1, 2, 3, 4, 5, 7, 10, 13))
VP_SUPPORTED_ILU_OPS = frozenset((0, 1, 2, 3, 4))
VP_OUTPUT_ADDRESSES = frozenset((0, 3, 4, 5, 6, 9, 10, 11, 12))


def default_pgraph_registers() -> list[int]:
    registers = [0] * PGRAPH_REGISTER_COUNT
    registers[0x033C // 4] = 0x0207
    registers[0x0344 // 4] = 0x0001
    registers[0x0350 // 4] = 0x8006
    registers[0x0354 // 4] = 0x0201
    registers[0x035C // 4] = 1
    registers[0x0360 // 4] = 0xFF
    registers[0x0364 // 4] = 0x0207
    registers[0x036C // 4] = 0xFF
    registers[0x0370 // 4] = 0x1E00
    registers[0x0374 // 4] = 0x1E00
    registers[0x0378 // 4] = 0x1E00
    return registers


def identity_matrix_words() -> list[int]:
    return [0x3F800000 if index % 5 == 0 else 0 for index in range(16)]


class CaptureError(RuntimeError):
    """Raised when a capture is corrupt or cannot be replayed exactly."""


def f32(value: float) -> float:
    """Round a scalar at a software rasterizer float assignment."""
    return float(struct.unpack("<f", struct.pack("<f", value))[0])


def project_uv(
    weights: tuple[float, float, float],
    a: tuple[float, float, float],
    b: tuple[float, float, float],
    c: tuple[float, float, float],
) -> tuple[float, float]:
    # Keep the producer's operation order. Premultiplying the barycentric
    # weights by 1/w before u or v can move a filtered channel by one.
    la, lb, lc = weights
    iw = f32(f32(f32(la * a[2]) + f32(lb * b[2])) + f32(lc * c[2]))
    inv = f32(1.0 / iw) if abs(iw) > 1e-9 else 0.0

    def component(i: int) -> float:
        x = f32(f32(la * a[i]) * a[2])
        y = f32(f32(lb * b[i]) * b[2])
        z = f32(f32(lc * c[i]) * c[2])
        return f32(f32(f32(x + y) + z) * inv)

    return component(0), component(1)


@dataclass(frozen=True)
class ComparisonEvent:
    category: str
    record_index: int
    signature: tuple[object, ...]
    details: dict[str, object]


@dataclass(frozen=True)
class ImmediateVertex:
    formats: tuple[int, ...]
    words: tuple[int, ...]


@dataclass(frozen=True)
class PgraphCheckpoint:
    sequence: int
    record_index: int
    method_index: int
    frame: int
    kind: str
    method: int
    data: int
    primitive: int
    count: int
    state_crc32: int
    surface: dict[str, int]
    pipeline: dict[str, int]
    indices: tuple[int, ...] = ()
    immediate: tuple[ImmediateVertex, ...] = ()


@dataclass
class PgraphReplayState:
    snapshot_index: int | None = field(default=None, kw_only=True)
    snapshot: dict[str, list[int]] = field(default_factory=dict, init=False)
    registers: list[int] = field(default_factory=default_pgraph_registers)
    subchannel_classes: list[int] = field(default_factory=lambda: [0] * 8)
    vertex_program: list[int] = field(default_factory=lambda: [0] * PGRAPH_VERTEX_PROGRAM_WORDS)
    transform_constants: list[int] = field(
        default_factory=lambda: [0] * PGRAPH_TRANSFORM_CONSTANT_WORDS
    )
    immediate_attributes: list[int] = field(
        default_factory=lambda: [0] * (PGRAPH_VERTEX_ATTRIBUTE_COUNT * 4)
    )
    immediate_formats: list[int] = field(
        default_factory=lambda: [0] * PGRAPH_VERTEX_ATTRIBUTE_COUNT
    )
    composite_matrix: list[int] = field(default_factory=identity_matrix_words)
    viewport_offset: list[int] = field(default_factory=lambda: [0] * 4)
    viewport_scale: list[int] = field(default_factory=lambda: [0x3F800000] * 4)
    element_indices: list[int] = field(default_factory=list)
    inline_words: list[int] = field(default_factory=list)
    immediate_words: list[int] = field(default_factory=list)
    vertex_formats: list[tuple[int, ...]] = field(default_factory=list)
    begin_op: int = 0
    immediate_vertices: int = 0
    inline_overflow: bool = False
    immediate_overflow: bool = False
    vp_write_word: int = 0
    vp_instruction_count: int = 0
    vp_start: int = 0
    vp_execution_mode: int = 0
    constant_write_word: int = 0
    checkpoint_count: int = 0
    color_mask: int = 0x01010101

    def reset_batch(self) -> None:
        self.element_indices.clear()
        self.inline_words.clear()
        self.immediate_words.clear()
        self.vertex_formats.clear()
        self.immediate_vertices = 0
        self.inline_overflow = False
        self.immediate_overflow = False

    def set_transform_constant(self, index: int, words: tuple[int, ...]) -> None:
        if 0 <= index < 192 and len(words) == 4:
            self.transform_constants[index * 4 : index * 4 + 4] = words

    def state_groups(self) -> dict[str, list[int]]:
        # Preserve the CRC word order, including the version word.
        scalar = [
            1,
            self.begin_op,
            self.immediate_vertices,
            self.inline_overflow,
            self.immediate_overflow,
            self.vp_write_word,
            self.vp_instruction_count,
            self.vp_start,
            self.vp_execution_mode,
            self.constant_write_word,
        ]
        return {
            "scalar": scalar,
            "subchannel_classes": self.subchannel_classes,
            "registers": self.registers,
            "vertex_program": self.vertex_program,
            "transform_constants": self.transform_constants,
            "immediate_attributes": self.immediate_attributes,
            "immediate_formats": self.immediate_formats,
            "composite_matrix": self.composite_matrix,
            "viewport_offset": self.viewport_offset,
            "viewport_scale": self.viewport_scale,
            "element_indices": self.element_indices,
            "inline_words": self.inline_words,
            "immediate_words": self.immediate_words,
        }

    def state_crc32(self) -> int:
        crc = 0
        for values in self.state_groups().values():
            crc = zlib.crc32(struct.pack(f"<{len(values)}I", *values), crc)
        return crc & 0xFFFFFFFF

    def checkpoint(
        self,
        record_index: int,
        method_index: int,
        frame: int,
        kind: str,
        method: int,
        data: int,
        count: int,
        indices: tuple[int, ...] = (),
    ) -> PgraphCheckpoint:
        if self.snapshot_index == self.checkpoint_count:
            # END clears the batch before apply_method returns.
            self.snapshot = {key: words.copy() for key, words in self.state_groups().items()}
        surface = {
            "clip_horizontal": self.registers[NV097_SET_SURFACE_CLIP_HORIZONTAL // 4],
            "clip_vertical": self.registers[NV097_SET_SURFACE_CLIP_VERTICAL // 4],
            "format": self.registers[NV097_SET_SURFACE_FORMAT // 4],
            "pitch": self.registers[NV097_SET_SURFACE_PITCH // 4],
            "color_offset": self.registers[NV097_SET_SURFACE_COLOR_OFFSET // 4],
            "zeta_offset": self.registers[NV097_SET_SURFACE_ZETA_OFFSET // 4],
        }
        pipeline = {
            "alpha_test": self.registers[0x0300 // 4],
            "blend": self.registers[0x0304 // 4],
            "depth_test": self.registers[0x030C // 4],
            "stencil_test": self.registers[0x032C // 4],
            "texture0_format": self.registers[0x1B04 // 4],
            "shader_stage_program": self.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4],
            "vp_execution_mode": self.vp_execution_mode,
            "vp_start": self.vp_start,
            "vp_instruction_count": self.vp_instruction_count,
        }
        immediate: tuple[ImmediateVertex, ...] = ()
        if kind == "immediate_batch" and not self.immediate_overflow:
            stride = PGRAPH_VERTEX_ATTRIBUTE_COUNT * 4
            immediate = tuple(
                ImmediateVertex(formats, tuple(self.immediate_words[i * stride : (i + 1) * stride]))
                for i, formats in enumerate(self.vertex_formats)
            )
        result = PgraphCheckpoint(
            sequence=self.checkpoint_count,
            record_index=record_index,
            method_index=method_index,
            frame=frame,
            kind=kind,
            method=method,
            data=data,
            primitive=self.begin_op,
            count=count,
            state_crc32=self.state_crc32(),
            surface=surface,
            pipeline=pipeline,
            indices=indices,
            immediate=immediate,
        )
        self.checkpoint_count += 1
        return result

    def apply_method(
        self,
        frame: int,
        subchannel: int,
        method: int,
        data: int,
        record_index: int,
        method_index: int,
        objects: dict[int, tuple[int, int]],
    ) -> PgraphCheckpoint | None:
        channel = subchannel & 7
        if method == 0:
            self.subchannel_classes[channel] = objects.get(data, (0, NV_CLASS_KELVIN))[1]
            return None

        class_id = self.subchannel_classes[channel] or NV_CLASS_KELVIN
        if class_id != NV_CLASS_KELVIN:
            return None
        if 0x180 <= method < 0x200 and data in objects:
            data = objects[data][0]

        method &= 0x1FFC
        self.registers[method // 4] = data

        if method == 0x0358:
            self.color_mask = data
        elif method == NV097_SET_TRANSFORM_EXECUTION_MODE:
            self.vp_execution_mode = data & 3
        elif method == NV097_SET_TRANSFORM_PROGRAM_LOAD:
            self.vp_write_word = data * 4
        elif method == NV097_SET_TRANSFORM_PROGRAM_START:
            self.vp_start = data
        elif method == NV097_SET_TRANSFORM_CONSTANT_LOAD:
            self.constant_write_word = data * 4
        elif NV097_SET_TRANSFORM_PROGRAM <= method < NV097_SET_TRANSFORM_PROGRAM + 0x80:
            if self.vp_write_word < len(self.vertex_program):
                self.vertex_program[self.vp_write_word] = data
                self.vp_write_word += 1
                self.vp_instruction_count = max(
                    self.vp_instruction_count, (self.vp_write_word + 3) // 4
                )
        elif NV097_SET_TRANSFORM_CONSTANT <= method < NV097_SET_TRANSFORM_CONSTANT + 0x80:
            if self.constant_write_word < len(self.transform_constants):
                self.transform_constants[self.constant_write_word] = data
                self.constant_write_word += 1
        elif 0x0680 <= method < 0x0680 + 16 * 4:
            self.composite_matrix[(method - 0x0680) // 4] = data
        elif 0x0A20 <= method < 0x0A20 + 4 * 4:
            component = (method - 0x0A20) // 4
            self.viewport_offset[component] = data
            self.transform_constants[0x3B * 4 + component] = data
        elif 0x0AF0 <= method < 0x0AF0 + 4 * 4:
            component = (method - 0x0AF0) // 4
            self.viewport_scale[component] = data
            self.transform_constants[0x3A * 4 + component] = data
        elif method == NV097_ARRAY_ELEMENT16:
            for index in (data & 0xFFFF, data >> 16):
                if len(self.element_indices) < PGRAPH_ELEMENT_INDEX_CAPACITY:
                    self.element_indices.append(index)
        elif method == NV097_ARRAY_ELEMENT32:
            if len(self.element_indices) < PGRAPH_ELEMENT_INDEX_CAPACITY:
                self.element_indices.append(data)
        elif method == NV097_INLINE_ARRAY:
            if len(self.inline_words) < PGRAPH_INLINE_WORD_CAPACITY:
                self.inline_words.append(data)
            else:
                self.inline_overflow = True
        elif NV097_SET_VERTEX_DATA2F_M <= method < NV097_SET_VERTEX_DATA2F_M + 16 * 8:
            relative = method - NV097_SET_VERTEX_DATA2F_M
            attribute = relative // 8
            component = (relative & 7) // 4
            self.immediate_attributes[attribute * 4 + component] = data
            self.immediate_formats[attribute] = 0x22
        elif NV097_SET_VERTEX_DATA4UB <= method < NV097_SET_VERTEX_DATA4UB + 16 * 4:
            attribute = (method - NV097_SET_VERTEX_DATA4UB) // 4
            self.immediate_attributes[attribute * 4] = data
            self.immediate_formats[attribute] = 0x40
        elif NV097_SET_VERTEX_DATA4F_M <= method < NV097_SET_VERTEX_DATA4F_M + 16 * 16:
            relative = method - NV097_SET_VERTEX_DATA4F_M
            attribute = relative // 16
            component = (relative & 15) // 4
            self.immediate_attributes[attribute * 4 + component] = data
            self.immediate_formats[attribute] = 0x42
        elif NV097_SET_VERTEX4F <= method < NV097_SET_VERTEX4F + 16:
            component = (method - NV097_SET_VERTEX4F) // 4
            self.immediate_attributes[component] = data
            self.immediate_formats[0] = 0x42

        # All four position setters can close an immediate vertex. Keep
        # the batch visible even when the pixel backend cannot render it.
        if method in (
            NV097_SET_VERTEX_DATA2F_M + 4,
            NV097_SET_VERTEX_DATA4UB,
            NV097_SET_VERTEX_DATA4F_M + 12,
            NV097_SET_VERTEX4F + 12,
        ):
            if (
                len(self.immediate_words) + PGRAPH_VERTEX_ATTRIBUTE_COUNT * 4
                <= PGRAPH_INLINE_WORD_CAPACITY
            ):
                self.immediate_words.extend(self.immediate_attributes)
                self.vertex_formats.append(tuple(self.immediate_formats))
                self.immediate_vertices += 1
            else:
                self.immediate_overflow = True

        if method == NV097_CLEAR_SURFACE:
            return self.checkpoint(record_index, method_index, frame, "clear", method, data, 0)
        if method == NV097_DRAW_ARRAYS:
            count = ((data >> 24) & 0xFF) + 1
            return self.checkpoint(
                record_index, method_index, frame, "draw_arrays", method, data, count
            )
        if method == NV097_SET_FLIP_STALL:
            return self.checkpoint(record_index, method_index, frame, "present", method, data, 0)
        if method == NV097_SET_BEGIN_END:
            if data != 0:
                self.reset_batch()
                self.begin_op = data
                return None
            if self.immediate_vertices:
                kind = "immediate_batch"
                count = self.immediate_vertices
            elif self.inline_words:
                kind = "inline_batch"
                count = len(self.inline_words)
            elif self.element_indices:
                kind = "indexed_batch"
                count = len(self.element_indices)
            else:
                self.begin_op = 0
                return None
            result = self.checkpoint(
                record_index,
                method_index,
                frame,
                kind,
                method,
                data,
                count,
                tuple(self.element_indices) if kind == "indexed_batch" else (),
            )
            self.reset_batch()
            self.begin_op = 0
            return result
        return None


@dataclass
class PixelMemoryRegion:
    address: int
    data: bytearray
    known: bytearray
    observation_cursor: int = 0

    @property
    def end(self) -> int:
        return self.address + len(self.data)

    def overlay_unknown(self, address: int, data: bytes, minimum_address: int | None = None) -> int:
        begin = max(self.address, address)
        if minimum_address is not None:
            begin = max(begin, minimum_address)
        end = min(self.end, address + len(data))
        conflicts = 0
        for absolute in range(begin, end):
            target = absolute - self.address
            source = absolute - address
            if self.known[target]:
                conflicts += self.data[target] != data[source]
            else:
                self.data[target] = data[source]
                self.known[target] = 1
        return conflicts


@dataclass
class CapturedPixelMemory:
    observations: list[tuple[int, bytes]] = field(default_factory=list)
    observation_pages: dict[int, list[int]] = field(default_factory=dict)
    regions: dict[int, PixelMemoryRegion] = field(default_factory=dict)
    observation_conflicts: int = 0
    vertex_pages: dict[int, tuple[bytearray, bytearray]] = field(default_factory=dict)

    def observe(self, address: int, data: bytes) -> None:
        self.vertex_pages.clear()
        observation_index = len(self.observations)
        self.observations.append((address, data))
        if data:
            for page in range(address >> 12, ((address + len(data) - 1) >> 12) + 1):
                self.observation_pages.setdefault(page, []).append(observation_index)
        for region in self.regions.values():
            self.observation_conflicts += region.overlay_unknown(address, data)
            region.observation_cursor = len(self.observations)

    def ensure(self, address: int, size: int) -> PixelMemoryRegion:
        region = self.regions.get(address)
        if region is None:
            region = PixelMemoryRegion(address, bytearray(size), bytearray(size))
            self.regions[address] = region
            for observed_address, observed_data in self.observations:
                self.observation_conflicts += region.overlay_unknown(
                    observed_address, observed_data
                )
            region.observation_cursor = len(self.observations)
        elif len(region.data) < size:
            old_end = region.end
            growth = size - len(region.data)
            region.data.extend(bytes(growth))
            region.known.extend(bytes(growth))
            for observed_address, observed_data in self.observations[: region.observation_cursor]:
                self.observation_conflicts += region.overlay_unknown(
                    observed_address, observed_data, old_end
                )
        for observed_address, observed_data in self.observations[region.observation_cursor :]:
            self.observation_conflicts += region.overlay_unknown(observed_address, observed_data)
        region.observation_cursor = len(self.observations)
        return region

    def find(self, address: int, size: int) -> PixelMemoryRegion | None:
        for region in self.regions.values():
            if region.address <= address and address + size <= region.end:
                return region
        return None

    def read_observed(self, address: int, size: int) -> bytes | None:
        """Read the newest captured bytes without treating guest input as replay output."""
        # Indexed meshes repeatedly fetch short attributes from the same pages.
        # Merge both address views in recording order once per page, keeping
        # missing bytes unknown. Cross-page reads use the general path below.
        offset = address & 4095
        if 0 < size <= 16 and offset + size <= 4096:
            base = address - offset
            if base not in self.vertex_pages:
                page = bytearray(4096)
                mask = bytearray(4096)
                bases = {base, 0x80000000 | (base & 0x03FFFFFF)}
                indices = {
                    i for start in bases for i in self.observation_pages.get(start >> 12, ())
                }
                for i in sorted(indices):
                    source, data = self.observations[i]
                    for start in bases:
                        left = max(source, start)
                        right = min(source + len(data), start + 4096)
                        if left < right:
                            page[left - start : right - start] = data[
                                left - source : right - source
                            ]
                            mask[left - start : right - start] = bytes([1]) * (right - left)
                if len(self.vertex_pages) >= 64:
                    self.vertex_pages.clear()
                self.vertex_pages[base] = page, mask
            page, mask = self.vertex_pages[base]
            return (
                bytes(page[offset : offset + size]) if all(mask[offset : offset + size]) else None
            )
        result = bytearray(size)
        known = bytearray(size)
        aliases = (address, 0x80000000 | (address & 0x03FFFFFF))
        candidates: set[int] = set()
        for candidate in aliases:
            if size:
                for page_index in range(candidate >> 12, ((candidate + size - 1) >> 12) + 1):
                    candidates.update(self.observation_pages.get(page_index, ()))
        for observation_index in sorted(candidates, reverse=True):
            observed_address, observed_data = self.observations[observation_index]
            for candidate in aliases:
                begin = max(candidate, observed_address)
                end = min(candidate + size, observed_address + len(observed_data))
                for absolute in range(begin, end):
                    target = absolute - candidate
                    if not known[target]:
                        result[target] = observed_data[absolute - observed_address]
                        known[target] = 1
            if all(known):
                return bytes(result)
        return None

    def clear_masked(
        self,
        address: int,
        pitch: int,
        height: int,
        min_x: int,
        max_x: int,
        min_y: int,
        max_y: int,
        bytes_per_pixel: int,
        mask: int,
        value: int,
    ) -> None:
        region = self.ensure(address, pitch * height)
        pixel_count = max_x - min_x + 1
        for y in range(min_y, max_y + 1):
            row = y * pitch + min_x * bytes_per_pixel
            for component in range(bytes_per_pixel):
                component_mask = 0xFF << (component * 8)
                if mask & component_mask:
                    begin = row + component
                    end = begin + pixel_count * bytes_per_pixel
                    byte = (value >> (component * 8)) & 0xFF
                    region.data[begin:end:bytes_per_pixel] = bytes([byte]) * pixel_count
                    region.known[begin:end:bytes_per_pixel] = bytes([1]) * pixel_count

    def zero(self, address: int, size: int) -> PixelMemoryRegion:
        region = self.ensure(address, size)
        region.data[:size] = bytes(size)
        region.known[:size] = bytes([1]) * size
        return region

    def copy_rows(
        self,
        source_address: int,
        source_pitch: int,
        destination_address: int,
        destination_pitch: int,
        width_bytes: int,
        height: int,
    ) -> None:
        source = self.find(source_address, source_pitch * height)
        destination = self.ensure(destination_address, destination_pitch * height)
        if source is None:
            return
        for y in range(height):
            source_begin = source_address - source.address + y * source_pitch
            destination_begin = destination_address - destination.address + y * destination_pitch
            destination.data[destination_begin : destination_begin + width_bytes] = source.data[
                source_begin : source_begin + width_bytes
            ]
            destination.known[destination_begin : destination_begin + width_bytes] = source.known[
                source_begin : source_begin + width_bytes
            ]


def resolve_dma_base(
    handle_or_instance: int,
    ramin: bytes,
    objects: dict[int, tuple[int, int]],
) -> int:
    if handle_or_instance == 0:
        return 0
    instance = objects.get(handle_or_instance, (handle_or_instance, 0))[0]
    if instance + 12 > len(ramin):
        return 0
    header: tuple[int, int, int] = struct.unpack_from("<III", ramin, instance)
    flags, _limit, frame = header
    object_class = flags & 0xFFF
    if object_class not in (2, 3, 0x3D):
        return 0
    return (frame & 0xFFFFF000) + ((flags >> 20) & 0xFFF)


@dataclass
class AaColorSurface:
    address: int
    pitch: int
    width: int
    height: int
    frame: int


@dataclass(frozen=True)
class OfflineVertex:
    x: float
    y: float
    z: float
    w: float
    color: int
    texture_u: float = 0.0
    texture_v: float = 0.0
    texture_inverse_w: float = 1.0
    second_uv: tuple[float, float, float] | None = None


@dataclass(frozen=True)
class OfflineSampler:
    source: bytes
    palette: tuple[int, ...]
    width: int
    height: int
    pitch: int
    bytes_per_pixel: int
    kind: int
    swizzled: bool
    address: int
    bilinear: bool
    block_bytes: int = 0


@lru_cache(maxsize=256)
def decode_dxt_block(block: bytes) -> tuple[int, ...]:
    """Decode a DXT1 or DXT3 block in row order, including punch-through alpha."""
    if len(block) not in (8, 16):
        raise ValueError("expected an 8-byte DXT1 or 16-byte DXT3 block")
    first, second, indices = struct.unpack_from("<HHI", block, len(block) - 8)

    def expand(word: int) -> int:
        red = (word >> 11) * 255 // 31
        green = ((word >> 5) & 63) * 255 // 63
        blue = (word & 31) * 255 // 31
        return 0xFF000000 | red << 16 | green << 8 | blue

    a, b = expand(first), expand(second)

    def mix(x: int, y: int) -> int:
        return sum(
            ((x * ((a >> shift) & 255) + y * ((b >> shift) & 255)) // (x + y)) << shift
            for shift in (0, 8, 16, 24)
        )

    explicit = len(block) == 16
    palette = (a, b, mix(2, 1), mix(1, 2)) if explicit or first > second else (a, b, mix(1, 1), 0)
    pixels = []
    for i in range(16):
        pixel = palette[(indices >> (2 * i)) & 3]
        if explicit:
            alpha = ((block[i // 2] >> ((i & 1) * 4)) & 15) * 17
            pixel = (pixel & 0xFFFFFF) | alpha << 24
        pixels.append(pixel)
    return tuple(pixels)


@dataclass
class OfflinePixelReplay:
    ramin: bytes
    objects: dict[int, tuple[int, int]]
    display_pitches: dict[int, int]
    memory: CapturedPixelMemory = field(default_factory=CapturedPixelMemory)
    aa_surface: AaColorSurface | None = None
    clears_executed: int = 0
    draws_executed: int = 0
    textured_draws_executed: int = 0
    triangles_executed: int = 0
    presents_executed: int = 0
    unsupported: dict[str, int] = field(default_factory=dict)
    pending_present: tuple[int, int] | None = None

    def surface_address(self, state: PgraphReplayState, color: bool) -> int:
        context_method = NV097_SET_CONTEXT_DMA_COLOR if color else NV097_SET_CONTEXT_DMA_ZETA
        offset_method = NV097_SET_SURFACE_COLOR_OFFSET if color else NV097_SET_SURFACE_ZETA_OFFSET
        base = resolve_dma_base(state.registers[context_method // 4], self.ramin, self.objects)
        return (base + state.registers[offset_method // 4]) & 0xFFFFFFFF

    @staticmethod
    def surface_geometry(state: PgraphReplayState) -> tuple[int, int, int]:
        pitch = state.registers[NV097_SET_SURFACE_PITCH // 4] & 0xFFFF
        if pitch == 0:
            pitch = 640 * 4
        horizontal = state.registers[NV097_SET_SURFACE_CLIP_HORIZONTAL // 4]
        vertical = state.registers[NV097_SET_SURFACE_CLIP_VERTICAL // 4]
        width = (horizontal & 0xFFFF) + (horizontal >> 16)
        if width <= 0 or width > pitch // 4:
            width = pitch // 4
        height = (vertical & 0xFFFF) + (vertical >> 16)
        if height <= 0 or height > 4096:
            height = 480
        return pitch, width, height

    def vertex_address(self, state: PgraphReplayState, attribute: int, index: int) -> int:
        context = state.registers[NV097_SET_CONTEXT_DMA_VERTEX // 4]
        base = resolve_dma_base(context, self.ramin, self.objects)
        offset = state.registers[(NV097_SET_VERTEX_DATA_ARRAY_OFFSET + attribute * 4) // 4]
        vertex_format = state.registers[(NV097_SET_VERTEX_DATA_ARRAY_FORMAT + attribute * 4) // 4]
        stride = (vertex_format >> 8) & 0xFF
        return (base + offset + index * stride) & 0xFFFFFFFF

    @staticmethod
    def vp_field(instruction: tuple[int, ...] | list[int], name: str) -> int:
        word, start, length = VP_FIELDS[name]
        return (instruction[word] >> start) & ((1 << length) - 1)

    @classmethod
    def vp_source(
        cls, instruction: tuple[int, ...] | list[int], source: str
    ) -> tuple[int, int, tuple[int, ...], bool]:
        if source == "c":
            register = (cls.vp_field(instruction, "c_register_high") << 2) | cls.vp_field(
                instruction, "c_register_low"
            )
        else:
            register = cls.vp_field(instruction, f"{source}_register")
        swizzle = tuple(
            cls.vp_field(instruction, f"{source}_swizzle_{component}") for component in "xyzw"
        )
        return (
            cls.vp_field(instruction, f"{source}_mux"),
            register,
            swizzle,
            bool(cls.vp_field(instruction, f"{source}_negate")),
        )

    @staticmethod
    def vp_used_sources(mac: int, ilu: int) -> set[str]:
        used: set[str] = set()
        if mac in (1, 13):
            used.add("a")
        elif mac in (2, 5, 7, 10):
            used.update(("a", "b"))
        elif mac == 3:
            used.update(("a", "c"))
        elif mac == 4:
            used.update(("a", "b", "c"))
        if ilu:
            used.add("c")
        return used

    def vertex_program_attributes(self, state: PgraphReplayState) -> set[int] | None:
        if state.vp_start < 0 or state.vp_start >= state.vp_instruction_count:
            return None
        attributes: set[int] = set()
        found_final = False
        for pc in range(state.vp_start, state.vp_instruction_count):
            instruction = state.vertex_program[pc * 4 : pc * 4 + 4]
            if len(instruction) != 4:
                return None
            mac = self.vp_field(instruction, "mac")
            ilu = self.vp_field(instruction, "ilu")
            if mac not in VP_SUPPORTED_MAC_OPS or ilu not in VP_SUPPORTED_ILU_OPS:
                return None
            for source_name in self.vp_used_sources(mac, ilu):
                mux, _register, _swizzle, _negate = self.vp_source(instruction, source_name)
                if mux not in (1, 2, 3):
                    return None
                if mux == 2:
                    attributes.add(self.vp_field(instruction, "vertex"))
            output_mask = self.vp_field(instruction, "output_mask")
            if output_mask and (
                self.vp_field(instruction, "output_bank") != 1
                or self.vp_field(instruction, "output_address") not in VP_OUTPUT_ADDRESSES
            ):
                return None
            if self.vp_field(instruction, "final"):
                found_final = True
                break
        return attributes if found_final else None

    def vertex_program_unsupported_reason(self, state: PgraphReplayState) -> str | None:
        attributes = self.vertex_program_attributes(state)
        if attributes is None:
            return "vertex_program_shape"
        for attribute in attributes:
            vertex_format = state.registers[
                (NV097_SET_VERTEX_DATA_ARRAY_FORMAT + attribute * 4) // 4
            ]
            value_type = vertex_format & 0xF
            count = (vertex_format >> 4) & 0xF
            stride = (vertex_format >> 8) & 0xFF
            if attribute != 0 and count == 0 and value_type == 2:
                continue
            if stride == 0 or not (
                (value_type == 2 and count in (1, 2, 3, 4))
                or (value_type == 0 and count == 4)
                or (value_type == 6 and count == 1)
            ):
                return "vertex_program_input_format"
        return None

    def read_vertex_program_inputs(
        self, state: PgraphReplayState, index: int, immediate: ImmediateVertex | None = None
    ) -> list[list[float]] | None:
        attributes = self.vertex_program_attributes(state)
        if attributes is None:
            return None
        inputs = [[0.0, 0.0, 0.0, 1.0] for _ in range(PGRAPH_VERTEX_ATTRIBUTE_COUNT)]
        for attribute in attributes:
            if immediate is not None:
                if immediate.formats[attribute] not in (0x22, 0x42):
                    return None
                count = immediate.formats[attribute] >> 4
                start = attribute * 4
                inputs[attribute][:count] = [
                    struct.unpack("<f", struct.pack("<I", word))[0]
                    for word in immediate.words[start : start + count]
                ]
                continue
            vertex_format = state.registers[
                (NV097_SET_VERTEX_DATA_ARRAY_FORMAT + attribute * 4) // 4
            ]
            value_type = vertex_format & 0xF
            count = (vertex_format >> 4) & 0xF
            if count == 0 and value_type == 2:
                # Disabled array slots keep the default (0,0,0,1).
                continue
            size = count * 4 if value_type == 2 else 4
            raw = self.memory.read_observed(self.vertex_address(state, attribute, index), size)
            if raw is None:
                return None
            if value_type == 2:
                values = struct.unpack(f"<{count}f", raw)
                inputs[attribute][:count] = values
            elif value_type == 6:
                packed = int.from_bytes(raw, "little")
                for component, width in enumerate((11, 11, 10)):
                    sign = 1 << (width - 1)
                    value = ((packed & (2 * sign - 1)) ^ sign) - sign
                    inputs[attribute][component] = max(-1.0, value / (sign - 1))
                    packed >>= width
            else:
                packed = struct.unpack("<I", raw)[0]
                inputs[attribute] = [
                    ((packed >> 16) & 0xFF) / 255.0,
                    ((packed >> 8) & 0xFF) / 255.0,
                    (packed & 0xFF) / 255.0,
                    ((packed >> 24) & 0xFF) / 255.0,
                ]
        return inputs

    @classmethod
    def execute_vertex_program(
        cls, state: PgraphReplayState, inputs: list[list[float]]
    ) -> tuple[list[float], list[list[float]], list[list[float]]] | None:
        registers = [[0.0, 0.0, 0.0, 0.0] for _ in range(13)]
        registers[12] = list(inputs[0])
        colors = [[0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0]]
        texcoords = [[0.0, 0.0, 0.0, 0.0] for _ in range(4)]
        fog = [0.0, 0.0, 0.0, 0.0]
        point_size = [0.0, 0.0, 0.0, 0.0]
        address_register = 0

        def read_source(instruction: list[int], source_name: str) -> list[float] | None:
            mux, register, swizzle, negate = cls.vp_source(instruction, source_name)
            if mux == 1:
                value = registers[min(register, 12)]
            elif mux == 2:
                value = inputs[cls.vp_field(instruction, "vertex") & 15]
            elif mux == 3:
                constant = cls.vp_field(instruction, "constant")
                if cls.vp_field(instruction, "relative"):
                    constant += address_register
                constant = max(0, min(191, constant))
                words = state.transform_constants[constant * 4 : constant * 4 + 4]
                value = list(struct.unpack("<4f", struct.pack("<4I", *words)))
            else:
                return None
            result = [value[component] for component in swizzle]
            return [-component for component in result] if negate else result

        def write_masked(destination: list[float], value: list[float], mask: int) -> None:
            for component in range(4):
                if mask & (1 << (3 - component)):
                    destination[component] = value[component]

        def output_destination(address: int) -> list[float] | None:
            if address == 0:
                return registers[12]
            if address in (3, 4):
                return colors[address - 3]
            if address == 5:
                return fog
            if address == 6:
                return point_size
            if 9 <= address <= 12:
                return texcoords[address - 9]
            return None

        for pc in range(state.vp_start, state.vp_instruction_count):
            instruction = state.vertex_program[pc * 4 : pc * 4 + 4]
            mac = cls.vp_field(instruction, "mac")
            ilu = cls.vp_field(instruction, "ilu")
            sources = {name: read_source(instruction, name) for name in ("a", "b", "c")}
            if any(sources[name] is None for name in cls.vp_used_sources(mac, ilu)):
                return None
            a = sources["a"] or [0.0] * 4
            b = sources["b"] or [0.0] * 4
            c = sources["c"] or [0.0] * 4
            mac_result: list[float] | None = None
            if mac == 13:
                address_register = math.floor(a[0])
            elif mac == 1:
                mac_result = list(a)
            elif mac == 2:
                mac_result = [a[i] * b[i] for i in range(4)]
            elif mac == 3:
                mac_result = [a[i] + c[i] for i in range(4)]
            elif mac == 4:
                mac_result = [a[i] * b[i] + c[i] for i in range(4)]
            elif mac == 5:
                value = sum(a[i] * b[i] for i in range(3))
                mac_result = [value] * 4
            elif mac == 7:
                value = sum(a[i] * b[i] for i in range(4))
                mac_result = [value] * 4
            elif mac == 10:
                mac_result = [max(a[i], b[i]) for i in range(4)]
            elif mac != 0:
                return None

            mac_mask = cls.vp_field(instruction, "mac_mask")
            output_register = min(cls.vp_field(instruction, "output_register"), 12)
            output_mask = cls.vp_field(instruction, "output_mask")
            output_mux = cls.vp_field(instruction, "output_mux")
            if mac_result is not None:
                if mac_mask:
                    write_masked(registers[output_register], mac_result, mac_mask)
                if output_mask and output_mux == 0:
                    destination = output_destination(cls.vp_field(instruction, "output_address"))
                    if destination is None:
                        return None
                    write_masked(destination, mac_result, output_mask)

            if ilu:
                if ilu == 1:
                    ilu_result = list(c)
                elif ilu in (2, 3):
                    value = c[0]
                    if ilu == 3:
                        minimum = 2.0**-64
                        if 0.0 <= value < minimum:
                            value = minimum
                        elif -minimum < value < 0.0:
                            value = -minimum
                    reciprocal = 1.0 / value if value != 0.0 else 0.0
                    ilu_result = [reciprocal] * 4
                elif ilu == 4:
                    magnitude = abs(c[0])
                    ilu_result = [1.0 / math.sqrt(magnitude) if magnitude else 0.0] * 4
                else:
                    return None
                ilu_mask = cls.vp_field(instruction, "ilu_mask")
                # Paired ILU writes R1 even when MAC only writes oPos.
                ilu_register = 1 if mac else output_register
                if ilu_mask:
                    write_masked(registers[ilu_register], ilu_result, ilu_mask)
                if output_mask and output_mux == 1:
                    destination = output_destination(cls.vp_field(instruction, "output_address"))
                    if destination is None:
                        return None
                    write_masked(destination, ilu_result, output_mask)
            if cls.vp_field(instruction, "final"):
                return list(registers[12]), colors, texcoords
        return None

    def read_program_vertex(
        self,
        state: PgraphReplayState,
        index: int,
        read_texture: bool,
        immediate: ImmediateVertex | None = None,
    ) -> OfflineVertex | None:
        inputs = self.read_vertex_program_inputs(state, index, immediate)
        if inputs is None:
            return None
        result = self.execute_vertex_program(state, inputs)
        if result is None:
            return None
        position, colors, texcoords = result
        if not all(math.isfinite(value) for value in position) or abs(position[3]) <= 1.0e-5:
            return None
        packed = [max(0, min(255, int(value * 255.0 + 0.5))) for value in colors[0]]
        color = (packed[3] << 24) | (packed[0] << 16) | (packed[1] << 8) | packed[2]
        if read_texture and color == 0xFF000000:
            color = 0xFFFFFFFF
        texture_u, texture_v, _texture_z, texture_q = texcoords[0]
        inverse_w = 1.0 / position[3]
        texture_inverse_w = inverse_w
        texture_mode = state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] & 0x1F
        if read_texture and texture_mode == 1 and abs(texture_q) > 1.0e-6:
            texture_u /= texture_q
            texture_v /= texture_q
            texture_inverse_w = texture_q * inverse_w
        second_uv = None
        if read_texture and state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] == 0x21:
            u, v, _, q = texcoords[1]
            if not all(math.isfinite(value) for value in (u, v, q)):
                return None
            second_uv = (u / q, v / q, q * inverse_w) if abs(q) > 1.0e-6 else (u, v, inverse_w)
        return OfflineVertex(
            position[0],
            position[1],
            position[2],
            position[3],
            color,
            texture_u,
            texture_v,
            texture_inverse_w,
            second_uv,
        )

    def read_vertex(
        self, state: PgraphReplayState, index: int, read_texture: bool = False
    ) -> OfflineVertex | None:
        if state.vp_execution_mode == 2 and state.vp_instruction_count:
            return self.read_program_vertex(state, index, read_texture)
        position_format = state.registers[NV097_SET_VERTEX_DATA_ARRAY_FORMAT // 4]
        position_type = position_format & 0xF
        position_count = (position_format >> 4) & 0xF
        position_stride = (position_format >> 8) & 0xFF
        if position_type != 2 or position_count not in (2, 3, 4) or position_stride == 0:
            return None
        raw_position = self.memory.read_observed(
            self.vertex_address(state, 0, index), position_count * 4
        )
        if raw_position is None:
            return None
        position = list(struct.unpack(f"<{position_count}f", raw_position))
        if position_count == 2:
            position.extend((0.0, 1.0))
        elif position_count == 3:
            position.append(1.0)

        color = 0xFFFFFFFF
        diffuse_format = state.registers[(NV097_SET_VERTEX_DATA_ARRAY_FORMAT + 3 * 4) // 4]
        diffuse_stride = (diffuse_format >> 8) & 0xFF
        if diffuse_stride and (diffuse_format & 0xF0):
            diffuse_type = diffuse_format & 0xF
            diffuse_count = (diffuse_format >> 4) & 0xF
            diffuse_size = 16 if diffuse_type == 2 else 4
            raw_diffuse = self.memory.read_observed(
                self.vertex_address(state, 3, index), diffuse_size
            )
            if raw_diffuse is None:
                return None
            if diffuse_type == 0 and diffuse_count == 4:
                color = struct.unpack("<I", raw_diffuse)[0]
            elif diffuse_type == 2 and diffuse_count == 4:
                channels = struct.unpack("<4f", raw_diffuse)
                packed = [max(0, min(255, int(value * 255.0 + 0.5))) for value in channels]
                color = (packed[3] << 24) | (packed[0] << 16) | (packed[1] << 8) | packed[2]
            else:
                return None

        texture_u = 0.0
        texture_v = 0.0
        texture_q = 1.0
        if read_texture:
            texture_format = state.registers[(NV097_SET_VERTEX_DATA_ARRAY_FORMAT + 9 * 4) // 4]
            texture_type = texture_format & 0xF
            texture_count = (texture_format >> 4) & 0xF
            texture_stride = (texture_format >> 8) & 0xFF
            if texture_type != 2 or texture_count not in (2, 3, 4) or texture_stride == 0:
                return None
            raw_texture = self.memory.read_observed(
                self.vertex_address(state, 9, index), texture_count * 4
            )
            if raw_texture is None:
                return None
            texture = struct.unpack(f"<{texture_count}f", raw_texture)
            texture_u = texture[0]
            texture_v = texture[1]
            if texture_count == 4:
                texture_q = texture[3]

        matrix = [
            struct.unpack("<f", struct.pack("<I", word))[0] for word in state.composite_matrix
        ]
        x, y, z, w = position

        def transform(row: int) -> float:
            xy = f32(f32(x * matrix[row]) + f32(y * matrix[row + 1]))
            xyz = f32(xy + f32(z * matrix[row + 2]))
            return f32(xyz + f32(w * matrix[row + 3]))

        transformed = tuple(transform(row) for row in range(0, 16, 4))
        if not all(math.isfinite(value) for value in transformed) or abs(transformed[3]) <= 1.0e-5:
            return None
        viewport = [
            struct.unpack("<f", struct.pack("<I", word))[0] for word in state.viewport_offset
        ]
        inverse_w = f32(1.0 / transformed[3])
        texture_mode = state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] & 0x1F
        texture_inverse_w = inverse_w
        if read_texture and texture_mode == 1 and abs(texture_q) > 1.0e-6:
            texture_u /= texture_q
            texture_v /= texture_q
            texture_inverse_w = texture_q * inverse_w
        return OfflineVertex(
            f32(f32(transformed[0] * inverse_w) + viewport[0]),
            f32(f32(transformed[1] * inverse_w) + viewport[1]),
            f32(transformed[2] * inverse_w),
            transformed[3],
            color,
            texture_u,
            texture_v,
            texture_inverse_w,
        )

    @staticmethod
    def texture_format_info(color_format: int) -> tuple[int, int, bool] | None:
        return {
            0x00: (1, 4, True),
            0x13: (1, 4, False),
            0x02: (2, 2, True),
            0x03: (2, 7, True),
            0x10: (2, 2, False),
            0x04: (2, 3, True),
            0x1D: (2, 3, False),
            0x05: (2, 1, True),
            0x11: (2, 1, False),
            0x06: (4, 0, True),
            0x07: (4, 10, True),
            0x0B: (1, 5, True),
            0x0C: (0, 0, True),
            0x0E: (0, 0, True),
            0x12: (4, 0, False),
            0x19: (1, 8, True),
            0x1F: (1, 8, False),
            0x1A: (2, 9, True),
            0x20: (2, 9, False),
            0x1C: (2, 7, False),
            0x1E: (4, 0, False),
        }.get(color_format)

    @staticmethod
    def swizzle_texel_index(x: int, y: int, log_width: int, log_height: int) -> int:
        result = 0
        output_bit = 0
        x_bit = 0
        y_bit = 0
        while x_bit < log_width or y_bit < log_height:
            if x_bit < log_width:
                result |= ((x >> x_bit) & 1) << output_bit
                output_bit += 1
                x_bit += 1
            if y_bit < log_height:
                result |= ((y >> y_bit) & 1) << output_bit
                output_bit += 1
                y_bit += 1
        return result

    @staticmethod
    def integer_log2(value: int) -> int:
        result = 0
        while (1 << result) < value:
            result += 1
        return result

    def build_sampler(
        self, state: PgraphReplayState, checkpoint: PgraphCheckpoint, stage: int = 0
    ) -> tuple[OfflineSampler | None, str | None]:
        prefix = checkpoint.kind if stage == 0 else f"{checkpoint.kind}_stage{stage}"

        def texture_register(method: int) -> int:
            return state.registers[(method + stage * 0x40) // 4]

        texture_format = texture_register(NV097_SET_TEXTURE_FORMAT)
        color_format = (texture_format >> 8) & 0xFF
        format_info = self.texture_format_info(color_format)
        if format_info is None:
            return None, f"{prefix}_texture_format"
        bytes_per_pixel, kind, swizzled = format_info
        size_u = (texture_format >> 20) & 0xF
        size_v = (texture_format >> 24) & 0xF
        image_rect = texture_register(NV097_SET_TEXTURE_IMAGE_RECT)
        if swizzled or image_rect == 0:
            width = 1 << size_u
            height = 1 << size_v
        else:
            width = image_rect >> 16
            height = image_rect & 0xFFFF
        if width <= 0 or height <= 0 or width > 4096 or height > 4096:
            return None, f"{prefix}_texture_dimensions"
        pitch = width * bytes_per_pixel
        if not swizzled:
            pitch = (texture_register(NV097_SET_TEXTURE_CONTROL1) >> 16) & 0xFFFF
            pitch = max(pitch, width * bytes_per_pixel)
        source_size = width * height * bytes_per_pixel if swizzled else pitch * height
        block_bytes = {0x0C: 8, 0x0E: 16}.get(color_format, 0)
        if block_bytes:
            pitch = ((width + 3) // 4) * block_bytes
            source_size = pitch * ((height + 3) // 4)
        context_method = NV097_SET_CONTEXT_DMA_B if texture_format & 3 else NV097_SET_CONTEXT_DMA_A
        texture_base = resolve_dma_base(
            state.registers[context_method // 4], self.ramin, self.objects
        )
        texture_address = (texture_base + texture_register(NV097_SET_TEXTURE_OFFSET)) & 0xFFFFFFFF
        # A previous draw may have written this texture. Never substitute a
        # captured read of the target for missing replay output.
        source: bytes | None
        rendered = self.memory.find(texture_address, source_size)
        if rendered is not None:
            start = texture_address - rendered.address
            end = start + source_size
            if not all(rendered.known[start:end]):
                return None, f"{prefix}_texture_input"
            source = bytes(rendered.data[start:end])
        else:
            source = self.memory.read_observed(texture_address, source_size)
        if source is None:
            return None, f"{prefix}_texture_input"

        palette = [0] * 256
        if kind == 5:
            palette_state = texture_register(NV097_SET_TEXTURE_PALETTE)
            palette_context = (
                NV097_SET_CONTEXT_DMA_B if palette_state & 1 else NV097_SET_CONTEXT_DMA_A
            )
            palette_base = resolve_dma_base(
                state.registers[palette_context // 4], self.ramin, self.objects
            )
            entry_count = 256 >> ((palette_state >> 2) & 3)
            palette_bytes = entry_count * 4
            if palette_base:
                palette_addresses = [palette_base + (palette_state & 0xFFFFFFC0)]
            else:
                aligned_down = palette_state & 0xFFFFFFF0
                aligned_up = min(0xFFFFFFFF, (palette_state + 0xF) & 0xFFFFFFF0)
                palette_addresses = [aligned_down]
                if aligned_up != aligned_down:
                    palette_addresses.append(aligned_up)
                hardware_address = palette_state & 0xFFFFFFC0
                if hardware_address not in palette_addresses:
                    palette_addresses.append(hardware_address)
            raw_palette = None
            for palette_address in palette_addresses:
                raw_palette = self.memory.read_observed(palette_address, palette_bytes)
                if raw_palette is not None:
                    break
            if raw_palette is None:
                return None, f"{prefix}_palette_input"
            palette[:entry_count] = struct.unpack(f"<{entry_count}I", raw_palette)

        return (
            OfflineSampler(
                source=source,
                palette=tuple(palette),
                width=width,
                height=height,
                pitch=pitch,
                bytes_per_pixel=bytes_per_pixel,
                block_bytes=block_bytes,
                kind=kind,
                swizzled=swizzled,
                address=texture_register(NV097_SET_TEXTURE_ADDRESS),
                bilinear=((texture_register(NV097_SET_TEXTURE_FILTER) >> 24) & 0xF) == 2,
            ),
            None,
        )

    @staticmethod
    def unpack_texel(raw: int, kind: int) -> int:
        alpha = 0xFF
        if kind == 0:
            return raw
        if kind == 10:
            return raw | 0xFF000000
        if kind == 1:
            red = ((raw >> 11) & 0x1F) << 3
            green = ((raw >> 5) & 0x3F) << 2
            blue = (raw & 0x1F) << 3
        elif kind in (2, 7):
            alpha = 255 if kind == 7 or raw & 0x8000 else 0
            red = ((raw >> 10) & 0x1F) << 3
            green = ((raw >> 5) & 0x1F) << 3
            blue = (raw & 0x1F) << 3
        elif kind == 3:
            alpha = ((raw >> 12) & 0xF) * 17
            red = ((raw >> 8) & 0xF) * 17
            green = ((raw >> 4) & 0xF) * 17
            blue = (raw & 0xF) * 17
        elif kind == 8:
            return ((raw & 255) << 24) | 0xFFFFFF
        elif kind == 9:
            return ((raw & 0xFF00) << 16) | ((raw & 255) * 0x010101)
        else:
            red = green = blue = raw & 0xFF
        return (alpha << 24) | (red << 16) | (green << 8) | blue

    def fetch_texel(self, sampler: OfflineSampler, x: int, y: int) -> int:
        x = max(0, min(sampler.width - 1, x))
        y = max(0, min(sampler.height - 1, y))
        if sampler.block_bytes:
            start = (y // 4) * sampler.pitch + (x // 4) * sampler.block_bytes
            block = sampler.source[start : start + sampler.block_bytes]
            return decode_dxt_block(block)[(y % 4) * 4 + x % 4]
        if sampler.swizzled:
            texel_index = self.swizzle_texel_index(
                x,
                y,
                self.integer_log2(sampler.width),
                self.integer_log2(sampler.height),
            )
            byte_offset = texel_index * sampler.bytes_per_pixel
        else:
            byte_offset = y * sampler.pitch + x * sampler.bytes_per_pixel
        if sampler.kind == 5:
            return sampler.palette[sampler.source[byte_offset]]
        raw = int.from_bytes(
            sampler.source[byte_offset : byte_offset + sampler.bytes_per_pixel], "little"
        )
        return self.unpack_texel(raw, sampler.kind)

    @staticmethod
    def address_coordinate(coordinate: float, mode: int) -> float:
        if mode == 1:
            return coordinate - math.floor(coordinate)
        if mode == 2:
            whole = math.floor(coordinate)
            fraction = coordinate - whole
            return 1.0 - fraction if whole & 1 else fraction
        return coordinate

    def sample_texture(self, sampler: OfflineSampler, u: float, v: float) -> int:
        u = self.address_coordinate(u, sampler.address & 0x7)
        v = self.address_coordinate(v, (sampler.address >> 8) & 0x7)
        if not sampler.bilinear:
            return self.fetch_texel(sampler, int(u * sampler.width), int(v * sampler.height))
        texture_x = u * sampler.width - 0.5
        texture_y = v * sampler.height - 0.5
        x0 = math.floor(texture_x)
        y0 = math.floor(texture_y)
        weight_x = texture_x - x0
        weight_y = texture_y - y0
        colors = (
            self.fetch_texel(sampler, x0, y0),
            self.fetch_texel(sampler, x0 + 1, y0),
            self.fetch_texel(sampler, x0, y0 + 1),
            self.fetch_texel(sampler, x0 + 1, y0 + 1),
        )
        output = 0
        for shift in range(0, 32, 8):
            channels = [float((color >> shift) & 0xFF) for color in colors]
            top = f32(channels[0] + f32((channels[1] - channels[0]) * weight_x))
            bottom = f32(channels[2] + f32((channels[3] - channels[2]) * weight_x))
            value = f32(top + f32(f32(bottom - top) * weight_y))
            output |= (int(value + 0.5) & 0xFF) << shift
        return output

    @staticmethod
    def combine_texture(state: PgraphReplayState, diffuse: int, texture: int) -> int:
        if (state.registers[0x1E60 // 4] & 0xFF) == 1:
            alpha_input = state.registers[0x0260 // 4]
            factor = state.registers[0x0A60 // 4]
            if alpha_input == 0x18110000:
                alpha = (texture >> 24) * (factor >> 24) // 255
                return (factor & 0xFFFFFF) | alpha << 24
            if alpha_input == 0x11200000:
                return (texture & 0xFFFFFF) | (factor & 0xFF000000)
            if alpha_input == 0x14200000:
                return (texture & 0xFFFFFF) | (diffuse & 0xFF000000)
        texture_only = (
            (state.registers[0x1E60 // 4] & 0xFF) == 1
            and state.registers[0x0AC0 // 4] == 0x08200000
            and state.registers[0x0260 // 4] == 0x18200000
        )
        if texture_only:
            return texture
        factor_color = state.registers[0x0AC0 // 4] == 0x08010000
        factor0 = state.registers[0x0A60 // 4]
        color_flags = state.registers[0x1E40 // 4] >> 12
        output = 0
        for shift in range(0, 32, 8):
            multiplier = factor0 if factor_color and shift != 24 else diffuse
            channel = ((multiplier >> shift) & 0xFF) * ((texture >> shift) & 0xFF) // 255
            if shift != 24 and color_flags & 0x10:
                channel = min(255, channel * 2)
            output |= channel << shift
        return output

    @staticmethod
    def triangle_indices(primitive: int, count: int) -> list[tuple[int, int, int]] | None:
        if primitive == 5:
            return [(index, index + 1, index + 2) for index in range(0, count - 2, 3)]
        if primitive == 6:
            return [(index, index + 1, index + 2) for index in range(count - 2)]
        if primitive in (7, 10):
            return [(0, index, index + 1) for index in range(1, count - 1)]
        if primitive == 8:
            return [
                triangle
                for index in range(0, count - 3, 4)
                for triangle in ((index, index + 1, index + 2), (index, index + 2, index + 3))
            ]
        if primitive == 9:
            return [
                triangle
                for index in range(0, count - 3, 2)
                for triangle in ((index, index + 1, index + 3), (index, index + 3, index + 2))
            ]
        return None

    @staticmethod
    def depth_pass(function: int, source: int, destination: int) -> bool:
        return {
            0x200: False,
            0x201: source < destination,
            0x202: source == destination,
            0x203: source <= destination,
            0x204: source > destination,
            0x205: source != destination,
            0x206: source >= destination,
        }.get(function, True)

    @staticmethod
    def depth_surface_known(
        region: PixelMemoryRegion, pitch: int, width: int, height: int, zeta_format: int
    ) -> bool:
        for y in range(height):
            row = y * pitch
            if zeta_format == 2:
                row_end = row + width * 4
                if any(
                    not all(region.known[row + component : row_end : 4]) for component in (1, 2, 3)
                ):
                    return False
            elif not all(region.known[row : row + width * 2]):
                return False
        return True

    @staticmethod
    def dual_texture_mode(state: PgraphReplayState) -> str | None:
        # Fixed-function draws share one stream. Programs can write
        # independent projective coordinates to oT0 and oT1.
        regs = state.registers
        if regs[0x1E70 // 4] != 0x21:
            return None
        if state.vp_execution_mode == 2:
            if not state.vp_instruction_count:
                return None
        else:
            for base in (NV097_SET_VERTEX_DATA_ARRAY_OFFSET, NV097_SET_VERTEX_DATA_ARRAY_FORMAT):
                if regs[base // 4 + 9] != regs[base // 4 + 10]:
                    return None
        control = regs[0x1E60 // 4]
        if control not in (1, 3):
            return None
        stages = tuple(
            (
                regs[0xAC0 // 4 + i],
                regs[0x260 // 4 + i],
                regs[0x1E40 // 4 + i],
                regs[0xAA0 // 4 + i],
            )
            for i in range(control)
        )
        if stages == ((0x08090000, 0x18190000, 0xC00, 0xC00),):
            return "product"
        if state.vp_execution_mode != 2 and stages == (
            (0x08200000, 0x18200000, 0xC00, 0xC00),
            (0x0C202009, 0x1C190000, 0xC00, 0xC00),
            (0x0C200000, 0x1C110000, 0xC00, 0xC00),
        ):
            return "add_textures"
        return None

    def draw_unsupported_reason(
        self, state: PgraphReplayState, checkpoint: PgraphCheckpoint
    ) -> str | None:
        prefix = checkpoint.kind
        if checkpoint.kind not in ("draw_arrays", "indexed_batch", "immediate_batch"):
            return checkpoint.kind
        if checkpoint.kind == "immediate_batch":
            if len(checkpoint.immediate) != checkpoint.count:
                return f"{prefix}_overflow"
            if state.vp_execution_mode != 2 or self.vertex_program_attributes(state) is None:
                return f"{prefix}_vertex_program_shape"
        elif state.vp_execution_mode == 2 and state.vp_instruction_count:
            vertex_program_reason = self.vertex_program_unsupported_reason(state)
            if vertex_program_reason is not None:
                return f"{prefix}_{vertex_program_reason}"
        if state.registers[0x0300 // 4]:
            return f"{prefix}_alpha_test"
        if state.registers[0x0304 // 4] and (
            state.registers[0x0344 // 4] != 0x0302
            or state.registers[0x0348 // 4] != 0x0303
            or state.registers[0x0350 // 4] != 0x8006
        ):
            return f"{prefix}_blend"
        if state.color_mask & 0x01010101 != 0x01010101:
            return f"{prefix}_color_mask"
        if state.registers[0x032C // 4]:
            return f"{prefix}_stencil"
        active_texture_stages = []
        for stage in range(4):
            stage_base = 0x1B00 + stage * 0x40
            texture_format = state.registers[(stage_base + 4) // 4]
            texture_control = state.registers[(stage_base + 12) // 4]
            texture_mode = (
                state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] >> (stage * 5)
            ) & 0x1F
            if texture_format and texture_control & 0x40000000 and texture_mode:
                active_texture_stages.append(stage)
        dual = active_texture_stages == [0, 1] and self.dual_texture_mode(state) is not None
        if not dual and any(stage != 0 for stage in active_texture_stages):
            return f"{prefix}_multitexture"
        texture_active = bool(active_texture_stages)
        if texture_active:
            texture_mode = state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] & 0x1F
            if texture_mode != 1:
                return f"{prefix}_texture_mode"
            color_format = (state.registers[NV097_SET_TEXTURE_FORMAT // 4] >> 8) & 0xFF
            if self.texture_format_info(color_format) is None:
                return f"{prefix}_texture_format"
        combiner_control = state.registers[0x1E60 // 4]
        # The XDK can swap operands or route a single color through AB.
        # Only accept matching RGB and alpha sources for each supported case.
        inputs = state.registers[0x0AC0 // 4], state.registers[0x0260 // 4]
        simple_ab = (
            (combiner_control & 0xFF) == 1
            and state.registers[0x1E40 // 4] == 0x00000C00
            and state.registers[0x0AA0 // 4] == 0x00000C00
            and (
                inputs == (0x04200000, 0x14200000)
                or (
                    texture_active
                    and inputs
                    in (
                        (0x04080000, 0x14180000),
                        (0x01200000, 0x18110000),
                        (0x08200000, 0x11200000),
                        (0x08200000, 0x14200000),
                    )
                )
                or (
                    not texture_active
                    and inputs in ((0x01200000, 0x14110000), (0x04200000, 0x14110000))
                )
            )
        )
        diffuse_combiner = (
            (combiner_control & 0xFF) == 1
            and state.registers[0x0AC0 // 4] == 0x00002004
            and state.registers[0x0260 // 4] == 0x00002014
            and state.registers[0x1E40 // 4] == 0x00000C00
            and state.registers[0x0AA0 // 4] == 0x00000C00
        )
        texture_combiner = (
            (combiner_control & 0xFF) == 1
            and state.registers[0x0AC0 // 4] == 0x08200000
            and state.registers[0x0260 // 4] == 0x18200000
            and state.registers[0x1E40 // 4] == 0x00000C00
            and state.registers[0x0AA0 // 4] == 0x00000C00
        )
        modulate_combiner = (
            (combiner_control & 0xFF) == 1
            and state.registers[0x0AC0 // 4] == 0x08040000
            and state.registers[0x0260 // 4] == 0x18140000
            and state.registers[0x1E40 // 4] in (0x00000C00, 0x00010C00)
            and state.registers[0x0AA0 // 4] == 0x00000C00
        )
        factor_modulate_combiner = (
            (combiner_control & 0xFF) == 1
            and state.registers[0x0AC0 // 4] == 0x08010000
            and state.registers[0x0260 // 4] == 0x18140000
            and state.registers[0x1E40 // 4] == 0x00000C00
            and state.registers[0x0AA0 // 4] == 0x00000C00
        )
        final_cw0 = state.registers[0x0288 // 4]
        final_cw1 = state.registers[0x028C // 4]
        final_passthrough = final_cw0 == 0x0000000C and ((final_cw1 >> 8) & 0xFF) == 0x1C
        known_combiner = (
            not combiner_control
            or dual
            or simple_ab
            or (
                texture_active
                and (texture_combiner or modulate_combiner or factor_modulate_combiner)
            )
            or (not texture_active and diffuse_combiner)
        )
        if not known_combiner or ((final_cw0 or final_cw1) and not final_passthrough):
            return f"{prefix}_combiner"
        if checkpoint.count < 3:
            return f"{prefix}_vertex_count"
        if self.triangle_indices(checkpoint.primitive, checkpoint.count) is None:
            return f"{prefix}_primitive"
        return None

    def write_fragment(
        self,
        state: PgraphReplayState,
        color_region: PixelMemoryRegion,
        depth_region: PixelMemoryRegion | None,
        color_pitch: int,
        depth_pitch: int,
        x: int,
        y: int,
        z: float,
        color: int,
        zeta_format: int,
    ) -> None:
        if state.registers[0x030C // 4] and depth_region is not None:
            depth_bytes = 4 if zeta_format == 2 else 2
            depth_max = 0xFFFFFF if zeta_format == 2 else 0xFFFF
            source_depth = int(max(0.0, min(float(depth_max), z)) + 0.5)
            depth_offset = y * depth_pitch + x * depth_bytes
            if zeta_format == 2:
                stored = struct.unpack_from("<I", depth_region.data, depth_offset)[0]
                destination_depth = stored >> 8
            else:
                stored = struct.unpack_from("<H", depth_region.data, depth_offset)[0]
                destination_depth = stored
            if not self.depth_pass(state.registers[0x0354 // 4], source_depth, destination_depth):
                return
            if state.registers[0x035C // 4]:
                if zeta_format == 2:
                    struct.pack_into(
                        "<I",
                        depth_region.data,
                        depth_offset,
                        (source_depth << 8) | (stored & 0xFF),
                    )
                else:
                    struct.pack_into("<H", depth_region.data, depth_offset, source_depth)
                depth_region.known[depth_offset : depth_offset + depth_bytes] = (
                    bytes([1]) * depth_bytes
                )

        color_offset = y * color_pitch + x * 4
        if state.registers[0x0304 // 4]:
            alpha = color >> 24
            if alpha == 0:
                return
            if alpha < 255:
                # The result depends on each corresponding destination
                # channel. Never promote an unknown destination to known.
                for channel in range(4):
                    offset = color_offset + channel
                    source = (color >> (channel * 8)) & 255
                    destination = color_region.data[offset]
                    color_region.data[offset] = (
                        source * alpha + destination * (255 - alpha) + 127
                    ) // 255
                return
        struct.pack_into("<I", color_region.data, color_offset, color)
        color_region.known[color_offset : color_offset + 4] = b"\x01\x01\x01\x01"

    def fill_triangle(
        self,
        state: PgraphReplayState,
        vertices: list[OfflineVertex],
        triangle: tuple[int, int, int],
        color_region: PixelMemoryRegion,
        depth_region: PixelMemoryRegion | None,
        color_pitch: int,
        depth_pitch: int,
        width: int,
        height: int,
        zeta_format: int,
        sampler: OfflineSampler | None,
        second_sampler: OfflineSampler | None = None,
    ) -> None:
        a, b, c = (vertices[index] for index in triangle)
        if min(a.w, b.w, c.w) <= 1.0e-5:
            return
        # Native edge differences are computed in float before the
        # rasterizer promotes them to double for row accumulation.
        ab_x, ab_y = f32(b.x - a.x), f32(b.y - a.y)
        bc_x, bc_y = f32(c.x - b.x), f32(c.y - b.y)
        ca_x, ca_y = f32(a.x - c.x), f32(a.y - c.y)
        area = f32(f32(ab_y * ca_x) - f32(ab_x * ca_y))
        if -1.0e-3 < area < 1.0e-3:
            return
        low_x = min(a.x, b.x, c.x)
        high_x = max(a.x, b.x, c.x)
        low_y = min(a.y, b.y, c.y)
        high_y = max(a.y, b.y, c.y)
        if high_x < 0.0 or high_y < 0.0 or low_x >= width or low_y >= height:
            return
        low_x = max(0.0, low_x)
        low_y = max(0.0, low_y)
        high_x = min(float(width - 1), high_x)
        high_y = min(float(height - 1), high_y)
        inverse_area = f32(1.0 / area)
        uv_a = a.texture_u, a.texture_v, a.texture_inverse_w
        uv_b = b.texture_u, b.texture_v, b.texture_inverse_w
        uv_c = c.texture_u, c.texture_v, c.texture_inverse_w
        channels = [
            ((vertex.color >> shift) & 0xFF) for vertex in (a, b, c) for shift in (24, 16, 8, 0)
        ]
        uniform = a.color == b.color == c.color
        factor_alpha = (
            state.registers[0x1E60 // 4] != 0 and state.registers[0x0260 // 4] == 0x14110000
        )
        factor = state.registers[0x0A60 // 4]
        factor_rgb = state.registers[0x0AC0 // 4] == 0x01200000
        diffuse_only = state.registers[0x1E60 // 4] and state.registers[0x0AC0 // 4] == 0x04200000
        dual_mode = self.dual_texture_mode(state) if second_sampler is not None else None
        for y in range(int(low_y), int(high_y) + 1):
            for x in range(int(low_x), int(high_x) + 1):
                pixel_x = x + 0.5
                pixel_y = y + 0.5
                weight_a = (bc_x * (pixel_y - b.y) - bc_y * (pixel_x - b.x)) * inverse_area
                weight_b = (ca_x * (pixel_y - c.y) - ca_y * (pixel_x - c.x)) * inverse_area
                weight_c = (ab_x * (pixel_y - a.y) - ab_y * (pixel_x - a.x)) * inverse_area
                if weight_a < -1.0e-4 or weight_b < -1.0e-4 or weight_c < -1.0e-4:
                    continue
                if uniform:
                    color = a.color
                else:
                    output = []
                    for component in range(4):
                        value = (
                            weight_a * channels[component]
                            + weight_b * channels[4 + component]
                            + weight_c * channels[8 + component]
                        )
                        output.append(max(0, min(255, int(value + 0.5))))
                    color = (output[0] << 24) | (output[1] << 16) | (output[2] << 8) | output[3]
                if factor_alpha:
                    alpha = (color >> 24) * (factor >> 24) // 255
                    color = (alpha << 24) | ((factor if factor_rgb else color) & 0xFFFFFF)
                if sampler is not None and not diffuse_only:
                    weights = f32(weight_a), f32(weight_b), f32(weight_c)
                    texture_u, texture_v = project_uv(weights, uv_a, uv_b, uv_c)
                    texture = self.sample_texture(sampler, texture_u, texture_v)
                    if state.registers[0x1B0C // 4] & 4 and texture >> 24 == 0:
                        continue
                    if second_sampler is not None:
                        u1, v1 = texture_u, texture_v
                        if a.second_uv and b.second_uv and c.second_uv:
                            u1, v1 = project_uv(weights, a.second_uv, b.second_uv, c.second_uv)
                        second = self.sample_texture(second_sampler, u1, v1)
                        if state.registers[0x1B4C // 4] & 4 and second >> 24 == 0:
                            continue
                        color = texture
                        if dual_mode == "add_textures":
                            alpha = (texture >> 24) * (second >> 24) * (factor >> 24)
                            color = ((alpha + 32512) // 65025) << 24
                            for shift in (0, 8, 16):
                                pair = ((texture >> shift) & 255) + ((second >> shift) & 255)
                                color |= min(255, pair) << shift
                        if dual_mode == "product":
                            color = sum(
                                ((((texture >> shift) & 255) * ((second >> shift) & 255)) // 255)
                                << shift
                                for shift in range(0, 32, 8)
                            )
                    else:
                        color = self.combine_texture(state, color, texture)
                z = weight_a * a.z + weight_b * b.z + weight_c * c.z
                self.write_fragment(
                    state,
                    color_region,
                    depth_region,
                    color_pitch,
                    depth_pitch,
                    x,
                    y,
                    z,
                    color,
                    zeta_format,
                )

    def execute_draw(self, state: PgraphReplayState, checkpoint: PgraphCheckpoint) -> None:
        reason = self.draw_unsupported_reason(state, checkpoint)
        if reason is not None:
            self.note_unsupported(reason)
            return
        texture_active = bool(
            state.registers[NV097_SET_TEXTURE_FORMAT // 4]
            and state.registers[NV097_SET_TEXTURE_CONTROL0 // 4] & 0x40000000
            and state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] & 0x1F
        )
        sampler = None
        second_sampler = None
        if texture_active:
            sampler, reason = self.build_sampler(state, checkpoint)
            if reason is not None:
                self.note_unsupported(reason)
                return
            assert sampler is not None
            if (
                state.registers[0x1B44 // 4]
                and state.registers[0x1B4C // 4] & 0x40000000
                and state.registers[NV097_SET_SHADER_STAGE_PROGRAM // 4] & 0x3E0
            ):
                second_sampler, reason = self.build_sampler(state, checkpoint, 1)
                if reason is not None:
                    self.note_unsupported(reason)
                    return
        source_indices = (
            checkpoint.indices
            if checkpoint.kind == "indexed_batch"
            else tuple(
                range(checkpoint.data & 0xFFFFFF, (checkpoint.data & 0xFFFFFF) + checkpoint.count)
            )
        )
        vertices: list[OfflineVertex] = []
        transformed: dict[int, OfflineVertex] = {}
        for index in source_indices:
            vertex = transformed.get(index)
            if checkpoint.immediate:
                vertex = self.read_program_vertex(
                    state, index, texture_active, checkpoint.immediate[index]
                )
            elif vertex is None:
                vertex = self.read_vertex(state, index, texture_active)
            if vertex is None:
                self.note_unsupported(f"{checkpoint.kind}_vertex_input")
                return
            transformed[index] = vertex
            vertices.append(vertex)

        color_pitch, width, height = self.surface_geometry(state)
        color_address = self.surface_address(state, True)
        if not state.registers[NV097_SET_SURFACE_COLOR_OFFSET // 4]:
            self.note_unsupported(f"{checkpoint.kind}_color_surface")
            return
        color_region = self.memory.ensure(color_address, color_pitch * height)

        depth_region = None
        depth_pitch = 0
        zeta_format = (state.registers[NV097_SET_SURFACE_FORMAT // 4] >> 4) & 0xF
        if state.registers[0x030C // 4]:
            if zeta_format not in (1, 2) or not state.registers[NV097_SET_SURFACE_ZETA_OFFSET // 4]:
                self.note_unsupported(f"{checkpoint.kind}_depth_surface")
                return
            depth_pitch = state.registers[NV097_SET_SURFACE_PITCH // 4] >> 16
            if depth_pitch == 0:
                depth_pitch = width * (4 if zeta_format == 2 else 2)
            depth_region = self.memory.ensure(
                self.surface_address(state, False), depth_pitch * height
            )
            if not self.depth_surface_known(depth_region, depth_pitch, width, height, zeta_format):
                self.note_unsupported(f"{checkpoint.kind}_depth_input")
                return

        triangles = self.triangle_indices(checkpoint.primitive, len(vertices))
        assert triangles is not None
        for triangle in triangles:
            self.fill_triangle(
                state,
                vertices,
                triangle,
                color_region,
                depth_region,
                color_pitch,
                depth_pitch,
                width,
                height,
                zeta_format,
                sampler,
                second_sampler,
            )
        if (state.registers[NV097_SET_SURFACE_FORMAT // 4] >> 12) & 0xF:
            self.aa_surface = AaColorSurface(
                color_address, color_pitch, width, height, checkpoint.frame
            )
        self.draws_executed += 1
        self.textured_draws_executed += int(texture_active)
        self.triangles_executed += len(triangles)

    def execute_clear(self, state: PgraphReplayState, frame: int, flags: int) -> None:
        color_pitch, width, height = self.surface_geometry(state)

        horizontal = state.registers[NV097_SET_CLEAR_RECT_HORIZONTAL // 4]
        vertical = state.registers[NV097_SET_CLEAR_RECT_VERTICAL // 4]
        min_x, max_x = horizontal & 0xFFFF, horizontal >> 16
        min_y, max_y = vertical & 0xFFFF, vertical >> 16
        if min_x >= width or min_y >= height or max_x < min_x or max_y < min_y:
            return
        max_x = min(max_x, width - 1)
        max_y = min(max_y, height - 1)

        color_address = 0
        if flags & 0xF0 and state.registers[NV097_SET_SURFACE_COLOR_OFFSET // 4]:
            color_address = self.surface_address(state, True)
            mask = 0
            if flags & 0x10:
                mask |= 0x00FF0000
            if flags & 0x20:
                mask |= 0x0000FF00
            if flags & 0x40:
                mask |= 0x000000FF
            if flags & 0x80:
                mask |= 0xFF000000
            self.memory.clear_masked(
                color_address,
                color_pitch,
                height,
                min_x,
                max_x,
                min_y,
                max_y,
                4,
                mask,
                state.registers[NV097_SET_COLOR_CLEAR_VALUE // 4],
            )

        surface_format = state.registers[NV097_SET_SURFACE_FORMAT // 4]
        zeta_format = (surface_format >> 4) & 0xF
        if flags & 0x03 and state.registers[NV097_SET_SURFACE_ZETA_OFFSET // 4] and zeta_format:
            zeta_address = self.surface_address(state, False)
            zeta_pitch = state.registers[NV097_SET_SURFACE_PITCH // 4] >> 16
            clear_value = state.registers[NV097_SET_ZSTENCIL_CLEAR_VALUE // 4]
            if zeta_format == 2:
                if zeta_pitch == 0:
                    zeta_pitch = width * 4
                mask = (0xFFFFFF00 if flags & 1 else 0) | (0x000000FF if flags & 2 else 0)
                self.memory.clear_masked(
                    zeta_address,
                    zeta_pitch,
                    height,
                    min_x,
                    max_x,
                    min_y,
                    max_y,
                    4,
                    mask,
                    clear_value,
                )
            elif zeta_format == 1 and flags & 1:
                if zeta_pitch == 0:
                    zeta_pitch = width * 2
                self.memory.clear_masked(
                    zeta_address,
                    zeta_pitch,
                    height,
                    min_x,
                    max_x,
                    min_y,
                    max_y,
                    2,
                    0xFFFF,
                    clear_value,
                )

        if color_address and ((surface_format >> 12) & 0xF):
            self.aa_surface = AaColorSurface(color_address, color_pitch, width, height, frame)
        self.clears_executed += 1

    def execute_present(self, state: PgraphReplayState, frame: int) -> None:
        destination_address = self.surface_address(state, True) & 0x0FFFFFFF
        source = self.aa_surface
        display_pitch = self.display_pitches.get(frame, 640 * 4)
        if source is not None and source.frame == frame and source.address != destination_address:
            width = min(source.width, display_pitch // 4)
            height = min(source.height, 480)
            self.memory.zero(destination_address, display_pitch * 480)
            self.memory.copy_rows(
                source.address,
                source.pitch,
                destination_address,
                display_pitch,
                width * 4,
                height,
            )
        self.pending_present = (frame, destination_address)
        self.presents_executed += 1

    def note_unsupported(self, kind: str) -> None:
        self.unsupported[kind] = self.unsupported.get(kind, 0) + 1

    def validate_scanout(self, payload: bytes) -> dict[str, object]:
        frame, address, width, height, expected_crc, size = unpack_fields(payload, 6, "scanout")
        expected = payload[24:]
        region = self.memory.find(address, width * height * 4)
        actual = bytearray(size)
        known_rgb_bytes = 0
        if region is not None:
            offset = address - region.address
            for pixel in range(width * height):
                source = offset + pixel * 4
                target = pixel * 4
                actual[target : target + 3] = region.data[source : source + 3]
                actual[target + 3] = 0xFF
                known_rgb_bytes += sum(region.known[source : source + 3])
        else:
            actual[3::4] = bytes([0xFF]) * (width * height)
        actual_crc = zlib.crc32(actual) & 0xFFFFFFFF
        complete = known_rgb_bytes == width * height * 3
        present_matches = self.pending_present == (frame, address)
        return {
            "frame": frame,
            "address": address,
            "width": width,
            "height": height,
            "expected_crc32": expected_crc,
            "actual_crc32": actual_crc,
            "complete": complete,
            "match": complete and present_matches and actual == expected,
            "present_matches": present_matches,
            "known_rgb_bytes": known_rgb_bytes,
            "total_rgb_bytes": width * height * 3,
        }


def unpack_fields(payload: bytes, count: int, name: str) -> tuple[int, ...]:
    size = count * 4
    if len(payload) < size:
        raise CaptureError(f"short {name} record: {len(payload)} < {size}")
    return struct.unpack_from(f"<{count}I", payload)


class PusherReplay:
    def __init__(self) -> None:
        self.state = 0
        self.get = 0
        self.put = 0
        self.subroutine = 0
        self.active = False
        self.methods: list[tuple[int, int, int, int]] = []
        self.address_errors: list[str] = []
        self.packet_errors: list[str] = []

    def begin_run(self, fields: tuple[int, ...]) -> None:
        frame, _host_mode, _base, get, put, state, _dcount, subroutine, _limit = fields
        self.frame = frame
        self.get = get
        self.put = put
        self.state = state
        self.subroutine = subroutine
        self.active = True

    def push_word(self, frame: int, address: int, word: int) -> None:
        if not self.active:
            self.packet_errors.append("push word appeared before a push-run record")
            return
        if frame < self.frame:
            self.packet_errors.append(
                f"push word frame moved backwards from {self.frame} to {frame}"
            )
        else:
            self.frame = frame
        if address != self.get:
            self.address_errors.append(
                f"frame {frame}: fetched 0x{address:08X}, expected 0x{self.get:08X}"
            )

        self.get = (address + 4) & 0xFFFFFFFF
        count = (self.state & 0x1FFC0000) >> 18
        if count:
            method = self.state & 0x1FFC
            subchannel = (self.state & 0xE000) >> 13
            self.methods.append((frame, subchannel, method, word))
            if (self.state & 1) == 0:
                method += 4
            count -= 1
            self.state &= ~(0x1FFC | 0x1FFC0000)
            self.state |= method & 0x1FFC
            self.state |= (count << 18) & 0x1FFC0000
            return

        if (word & 0xE0000003) == 0x20000000:
            self.get = word & 0x1FFFFFFC
        elif (word & 3) == 1:
            self.get = word & 0xFFFFFFFC
        elif (word & 3) == 2:
            if self.subroutine & 1:
                self.packet_errors.append("nested pusher call")
            else:
                self.subroutine = (self.get & 0xFFFFFFFC) | 1
                self.get = word & 0xFFFFFFFC
        elif word == 0x00020000:
            if (self.subroutine & 1) == 0:
                self.packet_errors.append("pusher return without a call")
            else:
                self.get = self.subroutine & 0xFFFFFFFC
                self.subroutine = 0
        elif (word & 0xE0030003) in (0, 0x40000000):
            incrementing = (word & 0xE0030003) == 0
            self.state &= 0xE0000000
            self.state |= word & (0x1FFC | 0xE000 | 0x1FFC0000)
            if not incrementing:
                self.state |= 1
        else:
            self.packet_errors.append(f"reserved packet word 0x{word:08X}")


def analyze_capture(path: Path, allow_truncated: bool = False) -> dict[str, object]:
    actual_size = path.stat().st_size
    record_counts: dict[int, int] = {}
    recorded_methods: list[tuple[int, ...]] = []
    replay = PusherReplay()
    scanouts: list[dict[str, int]] = []
    memory_bytes = 0
    memory_records = 0
    finish: tuple[int, ...] | None = None

    with path.open("rb") as stream:
        header_bytes = stream.read(HEADER.size)
        if len(header_bytes) != HEADER.size:
            raise CaptureError("capture header is truncated")
        magic, version, endian, header_size, target_frame, byte_limit = HEADER.unpack(header_bytes)
        if magic != MAGIC:
            raise CaptureError(f"bad capture magic: {magic!r}")
        if version not in SUPPORTED_VERSIONS:
            raise CaptureError(f"unsupported capture version {version}")
        if endian != ENDIAN_MARKER or header_size != HEADER.size:
            raise CaptureError("capture byte order or header size is invalid")
        if actual_size > byte_limit:
            raise CaptureError(f"capture size {actual_size} exceeds declared limit {byte_limit}")

        records_before_finish = 0
        while True:
            raw_header = stream.read(RECORD_HEADER.size)
            if not raw_header:
                break
            if len(raw_header) != RECORD_HEADER.size:
                raise CaptureError("record header is truncated")
            record_type, payload_size = RECORD_HEADER.unpack(raw_header)
            payload = stream.read(payload_size)
            if len(payload) != payload_size:
                raise CaptureError(
                    f"record {record_type} is truncated: {len(payload)} < {payload_size}"
                )
            if finish is not None:
                raise CaptureError("capture contains records after its finish footer")
            record_counts[record_type] = record_counts.get(record_type, 0) + 1

            if record_type == PUSH_RUN:
                fields = unpack_fields(payload, 9, "push-run")
                if len(payload) != 36:
                    raise CaptureError("push-run record has trailing data")
                replay.begin_run(fields)
            elif record_type == PUSH_WORD:
                fields = unpack_fields(payload, 3, "push-word")
                if len(payload) != 12:
                    raise CaptureError("push-word record has trailing data")
                replay.push_word(*fields)
            elif record_type == METHOD:
                fields = unpack_fields(payload, 4, "method")
                if len(payload) != 16:
                    raise CaptureError("method record has trailing data")
                recorded_methods.append(fields)
            elif record_type == MEMORY:
                address, size, expected_crc = unpack_fields(payload, 3, "memory")
                data = payload[12:]
                if len(data) != size:
                    raise CaptureError(
                        f"memory 0x{address:08X} size is {len(data)}, expected {size}"
                    )
                if zlib.crc32(data) & 0xFFFFFFFF != expected_crc:
                    raise CaptureError(f"memory 0x{address:08X} failed CRC validation")
                memory_bytes += size
                memory_records += 1
            elif record_type == SCANOUT:
                frame, address, width, height, expected_crc, size = unpack_fields(
                    payload, 6, "scanout"
                )
                pixels = payload[24:]
                if len(pixels) != size or size != width * height * 4:
                    raise CaptureError(f"frame {frame} scanout dimensions do not match payload")
                actual_crc = zlib.crc32(pixels) & 0xFFFFFFFF
                if actual_crc != expected_crc:
                    raise CaptureError(f"frame {frame} scanout failed CRC validation")
                scanouts.append(
                    {
                        "frame": frame,
                        "address": address,
                        "width": width,
                        "height": height,
                        "crc32": expected_crc,
                    }
                )
            elif record_type == RAMIN:
                size, expected_crc = unpack_fields(payload, 2, "RAMIN")
                data = payload[8:]
                if len(data) != size or zlib.crc32(data) & 0xFFFFFFFF != expected_crc:
                    raise CaptureError("RAMIN snapshot failed size or CRC validation")
            elif record_type == PGRAPH_STATE:
                unpack_fields(payload, 6, "PGRAPH state")
                if len(payload) != 24:
                    raise CaptureError("PGRAPH state record has trailing data")
            elif record_type == FINISH:
                finish = unpack_fields(payload, 5, "finish")
                if len(payload) != 20:
                    raise CaptureError("finish record has trailing data")
                if finish[2] != records_before_finish:
                    raise CaptureError(
                        f"finish reports {finish[2]} records, read {records_before_finish}"
                    )
            records_before_finish += 1

    if finish is None:
        raise CaptureError("capture has no finish record")
    footer_target, completed_frame, _count, truncated, output_crc = finish
    if footer_target != target_frame or completed_frame != target_frame:
        raise CaptureError(
            f"capture completed frame {completed_frame}, expected target {target_frame}"
        )
    if truncated and not allow_truncated:
        raise CaptureError("capture reached its byte limit; rerun with a larger limit")

    method_mismatches = []
    for index, (actual, expected) in enumerate(zip(replay.methods, recorded_methods, strict=False)):
        if actual != expected:
            method_mismatches.append(f"method {index}: replay {actual!r}, capture {expected!r}")
            if len(method_mismatches) == 8:
                break
    if len(replay.methods) != len(recorded_methods):
        method_mismatches.append(
            f"replayed {len(replay.methods)} methods, captured {len(recorded_methods)}"
        )

    replay_errors = replay.address_errors + replay.packet_errors + method_mismatches
    if replay_errors:
        raise CaptureError("PFIFO replay diverged:\n  " + "\n  ".join(replay_errors[:16]))
    if scanouts and scanouts[-1]["crc32"] != output_crc:
        raise CaptureError(
            f"footer CRC 0x{output_crc:08X} does not match final scanout "
            f"0x{scanouts[-1]['crc32']:08X}"
        )

    return {
        "schema_version": 1,
        "capture": str(path.resolve()),
        "capture_bytes": actual_size,
        "byte_limit": byte_limit,
        "target_frame": target_frame,
        "truncated": bool(truncated),
        "push_runs": record_counts.get(PUSH_RUN, 0),
        "push_words": record_counts.get(PUSH_WORD, 0),
        "methods": len(recorded_methods),
        "memory_records": memory_records,
        "memory_bytes": memory_bytes,
        "ramin_snapshots": record_counts.get(RAMIN, 0),
        "scanouts": scanouts,
        "output_crc32": f"0x{output_crc:08X}",
        "replay": "pass",
    }


def discover_ramin_objects(ramin: bytes) -> dict[int, tuple[int, int]]:
    objects: dict[int, tuple[int, int]] = {}
    for offset in range(0, len(ramin) - 7, 8):
        handle, context = struct.unpack_from("<II", ramin, offset)
        if handle == 0 or (context & 0x80000000) == 0:
            continue
        instance = (context & 0xFFFF) << 4
        if instance + 4 > len(ramin):
            continue
        class_id = struct.unpack_from("<I", ramin, instance)[0] & 0xFF
        if class_id != 0:
            objects.setdefault(handle, (instance, class_id))
    return objects


def checkpoint_json(checkpoint: PgraphCheckpoint | None) -> dict[str, object] | None:
    if checkpoint is None:
        return None
    return {
        "sequence": checkpoint.sequence,
        "record_index": checkpoint.record_index,
        "method_index": checkpoint.method_index,
        "frame": checkpoint.frame,
        "kind": checkpoint.kind,
        "method": checkpoint.method,
        "data": checkpoint.data,
        "primitive": checkpoint.primitive,
        "count": checkpoint.count,
        "index_count": len(checkpoint.indices),
        "state_crc32": checkpoint.state_crc32,
        "surface": checkpoint.surface,
        "pipeline": checkpoint.pipeline,
    }


def replay_pgraph(path: Path, *, snapshot_index: int | None = None) -> dict[str, object]:
    analysis = analyze_capture(path)
    ramin = b""
    events: list[tuple[int, ...]] = []

    with path.open("rb") as stream:
        stream.seek(HEADER.size)
        record_index = 0
        while raw_header := stream.read(RECORD_HEADER.size):
            record_type, payload_size = RECORD_HEADER.unpack(raw_header)
            payload = stream.read(payload_size)
            if record_type == RAMIN:
                size, _crc = unpack_fields(payload, 2, "RAMIN")
                ramin = payload[8 : 8 + size]
            elif record_type == METHOD:
                frame, subchannel, method, data = unpack_fields(payload, 4, "method")
                events.append((METHOD, record_index, frame, subchannel, method, data))
            elif record_type == PGRAPH_STATE:
                frame, index, *words = unpack_fields(payload, 6, "PGRAPH state")
                events.append((PGRAPH_STATE, record_index, frame, index, *words))
            record_index += 1

    objects = discover_ramin_objects(ramin)
    state = PgraphReplayState(snapshot_index=snapshot_index)
    checkpoints: list[PgraphCheckpoint] = []
    kelvin_methods = 0
    method_index = 0
    for event in events:
        if event[0] == PGRAPH_STATE:
            _kind, _record_index, _frame, index, *words = event
            state.set_transform_constant(index, tuple(words))
            continue
        _kind, record_index, frame, subchannel, method, data = event
        class_before = state.subchannel_classes[subchannel & 7] or NV_CLASS_KELVIN
        checkpoint = state.apply_method(
            frame,
            subchannel,
            method,
            data,
            record_index,
            method_index,
            objects,
        )
        if method == 0:
            class_before = state.subchannel_classes[subchannel & 7]
        if class_before == NV_CLASS_KELVIN:
            kelvin_methods += 1
        if checkpoint is not None:
            if state.snapshot:
                return {"snapshot": state.snapshot}
            checkpoints.append(checkpoint)
        method_index += 1

    if snapshot_index is not None:
        if snapshot_index != len(checkpoints):
            raise CaptureError("checkpoint unavailable during state comparison")
        return {"snapshot": state.state_groups()}
    counts: dict[str, int] = {}
    for checkpoint in checkpoints:
        counts[checkpoint.kind] = counts.get(checkpoint.kind, 0) + 1
    return {
        "schema_version": 1,
        "capture": str(path.resolve()),
        "target_frame": analysis["target_frame"],
        "methods": method_index,
        "kelvin_methods": kelvin_methods,
        "ramin_objects": len(objects),
        "memory_records": analysis["memory_records"],
        "memory_bytes": analysis["memory_bytes"],
        "checkpoint_count": len(checkpoints),
        "checkpoint_counts": counts,
        "final_state_crc32": state.state_crc32(),
        "checkpoints": [checkpoint_json(checkpoint) for checkpoint in checkpoints],
    }


def scanout_memory_records(path: Path) -> tuple[set[int], dict[int, int]]:
    excluded: set[int] = set()
    display_pitches: dict[int, int] = {}
    previous_memory: tuple[int, int] | None = None
    with path.open("rb") as stream:
        stream.seek(HEADER.size)
        record_index = 0
        while raw_header := stream.read(RECORD_HEADER.size):
            record_type, payload_size = RECORD_HEADER.unpack(raw_header)
            payload = stream.read(payload_size)
            if record_type == SCANOUT:
                frame, _address, width, _height, _crc, size = unpack_fields(payload, 6, "scanout")
                display_pitches[frame] = width * 4
                if previous_memory is not None and previous_memory[1] == size:
                    excluded.add(previous_memory[0])
            previous_memory = None
            if record_type == MEMORY:
                _address, size, _crc = unpack_fields(payload, 3, "memory")
                previous_memory = (record_index, size)
            record_index += 1
    return excluded, display_pitches


def replay_pixels(path: Path) -> dict[str, object]:
    analysis = analyze_capture(path)
    excluded_memory, display_pitches = scanout_memory_records(path)
    state = PgraphReplayState()
    backend = OfflinePixelReplay(b"", {}, display_pitches)
    scanouts: list[dict[str, object]] = []
    input_memory_records = 0
    input_memory_bytes = 0
    method_index = 0
    pending_draw: PgraphCheckpoint | None = None
    initial_binding: tuple[int, int] | None = None

    with path.open("rb") as stream:
        stream.seek(HEADER.size)
        record_index = 0
        while raw_header := stream.read(RECORD_HEADER.size):
            record_type, payload_size = RECORD_HEADER.unpack(raw_header)
            payload = stream.read(payload_size)
            if pending_draw is not None and record_type != MEMORY:
                backend.execute_draw(state, pending_draw)
                pending_draw = None
            # Only a complete zero observation immediately following the
            # first-frame binding can establish an untouched color surface.
            if initial_binding is not None:
                if record_type == MEMORY and record_index not in excluded_memory:
                    address, size, _crc = unpack_fields(payload, 3, "memory")
                    if (address, size) == initial_binding and not any(payload[12:]):
                        backend.memory.ensure(address, size)
                initial_binding = None
            if record_type == RAMIN:
                size, _crc = unpack_fields(payload, 2, "RAMIN")
                backend.ramin = payload[8 : 8 + size]
                backend.objects = discover_ramin_objects(backend.ramin)
            elif record_type == MEMORY and record_index not in excluded_memory:
                address, size, _crc = unpack_fields(payload, 3, "memory")
                backend.memory.observe(address, payload[12 : 12 + size])
                input_memory_records += 1
                input_memory_bytes += size
            elif record_type == METHOD:
                frame, subchannel, method, data = unpack_fields(payload, 4, "method")
                checkpoint = state.apply_method(
                    frame,
                    subchannel,
                    method,
                    data,
                    record_index,
                    method_index,
                    backend.objects,
                )
                if frame == 0 and method == NV097_SET_SURFACE_CLIP_VERTICAL:
                    pitch, _, height = backend.surface_geometry(state)
                    color_address = backend.surface_address(state, True)
                    if color_address and pitch * height <= 16 * 1024 * 1024:
                        initial_binding = color_address, pitch * height
                method_index += 1
                if checkpoint is not None:
                    if checkpoint.kind == "clear":
                        backend.execute_clear(state, frame, checkpoint.data)
                    elif checkpoint.kind == "present":
                        backend.execute_present(state, frame)
                    elif checkpoint.kind in ("draw_arrays", "indexed_batch", "immediate_batch"):
                        pending_draw = checkpoint
                    else:
                        backend.note_unsupported(checkpoint.kind)
            elif record_type == PGRAPH_STATE:
                _frame, index, *words = unpack_fields(payload, 6, "PGRAPH state")
                state.set_transform_constant(index, tuple(words))
            elif record_type == SCANOUT:
                scanouts.append(backend.validate_scanout(payload))
            record_index += 1

    if pending_draw is not None:
        backend.execute_draw(state, pending_draw)

    complete = bool(scanouts) and all(scanout["complete"] for scanout in scanouts)
    matches = complete and all(scanout["match"] for scanout in scanouts)
    supported = not backend.unsupported and backend.memory.observation_conflicts == 0
    status = "pass" if matches and supported else "partial"
    return {
        "schema_version": 1,
        "capture": str(path.resolve()),
        "target_frame": analysis["target_frame"],
        "status": status,
        "methods": method_index,
        "clears_executed": backend.clears_executed,
        "draws_executed": backend.draws_executed,
        "textured_draws_executed": backend.textured_draws_executed,
        "triangles_executed": backend.triangles_executed,
        "presents_executed": backend.presents_executed,
        "unsupported_checkpoints": backend.unsupported,
        "input_memory_records": input_memory_records,
        "input_memory_bytes": input_memory_bytes,
        "excluded_scanout_reads": len(excluded_memory),
        "observation_conflicts": backend.memory.observation_conflicts,
        "conflict_free": backend.memory.observation_conflicts == 0,
        "complete": complete,
        "match": matches and supported,
        "scanouts": scanouts,
    }


def pixel_main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        prog="nv2a_capture pixels",
        description="Replay captured clear, fixed-function draw, and present pixels offline.",
    )
    parser.add_argument("capture", type=Path)
    parser.add_argument("--json", action="store_true", help="emit JSON pixel report")
    args = parser.parse_args(argv)
    try:
        result = replay_pixels(args.capture)
    except (OSError, CaptureError) as error:
        print(f"nv2a_capture pixels: INVALID: {error}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        status = result["status"]
        scanouts = result["scanouts"]
        unsupported = result["unsupported_checkpoints"]
        assert isinstance(status, str)
        assert isinstance(scanouts, list)
        assert isinstance(unsupported, dict)
        print(
            f"nv2a_capture pixels: {status.upper()} "
            f"clears={result['clears_executed']} "
            f"draws={result['draws_executed']} "
            f"textured={result['textured_draws_executed']} "
            f"triangles={result['triangles_executed']} "
            f"presents={result['presents_executed']} "
            f"scanouts={len(scanouts)} "
            f"unsupported={sum(unsupported.values())} "
            f"conflicts={result['observation_conflicts']}"
        )
        for scanout in scanouts:
            print(
                f"  frame={scanout['frame']} complete={scanout['complete']} "
                f"match={scanout['match']} actual=0x{scanout['actual_crc32']:08X} "
                f"expected=0x{scanout['expected_crc32']:08X}"
            )
    return 0 if result["match"] else 1


def pgraph_checkpoint_signature(checkpoint: dict[str, object]) -> tuple[object, ...]:
    return (
        checkpoint["frame"],
        checkpoint["kind"],
        checkpoint["method"],
        checkpoint["data"],
        checkpoint["primitive"],
        checkpoint["count"],
        checkpoint["state_crc32"],
    )


def state_differences(baseline: Path, candidate: Path, index: int) -> dict[str, object]:
    left = replay_pgraph(baseline, snapshot_index=index)["snapshot"]
    right = replay_pgraph(candidate, snapshot_index=index)["snapshot"]
    assert isinstance(left, dict) and isinstance(right, dict)
    changes = []
    count = 0
    for group, words in left.items():
        for offset, (old, new) in enumerate(zip_longest(words, right[group])):
            if old == new:
                continue
            count += 1
            if count <= 64:
                key = f"method 0x{offset * 4:04X}" if group == "registers" else f"{group}[{offset}]"
                changes.append({"field": key, "baseline": old, "candidate": new})
    return {"count": count, "changes": changes}


def compare_pgraph_replays(baseline_path: Path, candidate_path: Path) -> dict[str, object]:
    baseline = replay_pgraph(baseline_path)
    candidate = replay_pgraph(candidate_path)
    baseline_checkpoints = baseline["checkpoints"]
    candidate_checkpoints = candidate["checkpoints"]
    assert isinstance(baseline_checkpoints, list)
    assert isinstance(candidate_checkpoints, list)
    shared = min(len(baseline_checkpoints), len(candidate_checkpoints))
    divergence = None
    for index in range(shared):
        if pgraph_checkpoint_signature(baseline_checkpoints[index]) != pgraph_checkpoint_signature(
            candidate_checkpoints[index]
        ):
            divergence = {
                "index": index,
                "baseline": baseline_checkpoints[index],
                "candidate": candidate_checkpoints[index],
            }
            break
    if divergence is None and len(baseline_checkpoints) != len(candidate_checkpoints):
        divergence = {
            "index": shared,
            "baseline": (
                baseline_checkpoints[shared] if shared < len(baseline_checkpoints) else None
            ),
            "candidate": (
                candidate_checkpoints[shared] if shared < len(candidate_checkpoints) else None
            ),
        }
    if divergence is None and baseline["final_state_crc32"] != candidate["final_state_crc32"]:
        divergence = {
            "index": shared,
            "baseline": {"final_state_crc32": baseline["final_state_crc32"]},
            "candidate": {"final_state_crc32": candidate["final_state_crc32"]},
        }
    if divergence and divergence["baseline"] and divergence["candidate"]:
        divergence["state_diff"] = state_differences(
            baseline_path, candidate_path, divergence["index"]
        )
    return {
        "schema_version": 1,
        "equal": divergence is None,
        "baseline": baseline,
        "candidate": candidate,
        "first_divergence": divergence,
    }


def format_pgraph_checkpoint(checkpoint: dict[str, object] | None) -> str:
    if checkpoint is None:
        return "<missing>"
    if "kind" not in checkpoint:
        return f"final_state_crc32=0x{checkpoint['final_state_crc32']:08X}"
    return (
        f"{checkpoint['kind']} frame={checkpoint['frame']} "
        f"method=0x{checkpoint['method']:04X} data=0x{checkpoint['data']:08X} "
        f"primitive=0x{checkpoint['primitive']:02X} count={checkpoint['count']} "
        f"state_crc32=0x{checkpoint['state_crc32']:08X}"
    )


def pgraph_main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        prog="nv2a_capture pgraph",
        description="Replay captured PGRAPH state and emit deterministic checkpoints.",
    )
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path, nargs="?")
    parser.add_argument("--json", action="store_true", help="emit JSON replay report")
    args = parser.parse_args(argv)
    try:
        if args.candidate is None:
            result = replay_pgraph(args.baseline)
        else:
            result = compare_pgraph_replays(args.baseline, args.candidate)
    except (OSError, CaptureError) as error:
        print(f"nv2a_capture pgraph: INVALID: {error}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    elif args.candidate is None:
        print(
            "nv2a_capture pgraph: PASS "
            f"methods={result['methods']} checkpoints={result['checkpoint_count']} "
            f"state_crc32=0x{result['final_state_crc32']:08X}"
        )
    elif result["equal"]:
        baseline = result["baseline"]
        assert isinstance(baseline, dict)
        print(
            "nv2a_capture pgraph: MATCH "
            f"checkpoints={baseline['checkpoint_count']} "
            f"state_crc32=0x{baseline['final_state_crc32']:08X}"
        )
    else:
        divergence = result["first_divergence"]
        assert isinstance(divergence, dict)
        print(f"nv2a_capture pgraph: DIFFER at checkpoint {divergence['index']}")
        print(f"  baseline : {format_pgraph_checkpoint(divergence['baseline'])}")
        print(f"  candidate: {format_pgraph_checkpoint(divergence['candidate'])}")
        if diff := divergence.get("state_diff"):
            print(f"  Changed state words: {diff['count']}")
            for change in diff["changes"]:
                print(f"  {change['field']}: {change['baseline']} -> {change['candidate']}")
    return 0 if args.candidate is None or result["equal"] else 1


def normalize_run_address(value: int, host_mode: bool, base: int) -> int:
    if not host_mode or value == 0:
        return value
    return (value - base) & 0xFFFFFFFF


def normalize_control_word(word: int, host_mode: bool, base: int, method_data: bool) -> int:
    if not host_mode or method_data:
        return word
    if (word & 0xE0000003) == 0x20000000:
        target = normalize_run_address(word & 0x1FFFFFFC, True, base)
        return 0x20000000 | (target & 0x1FFFFFFC)
    if (word & 3) == 1:
        target = normalize_run_address(word & 0xFFFFFFFC, True, base)
        return (target & 0xFFFFFFFC) | 1
    if (word & 3) == 2:
        target = normalize_run_address(word & 0xFFFFFFFC, True, base)
        return (target & 0xFFFFFFFC) | 2
    return word


def comparison_events(path: Path, strict_addresses: bool = False) -> list[ComparisonEvent]:
    # Validate the complete bundle and its internal PFIFO replay before using it
    # as either side of a comparison.
    analyze_capture(path)
    events: list[ComparisonEvent] = []
    details: dict[str, object]
    host_mode = False
    run_base = 0
    replay = PusherReplay()

    with path.open("rb") as stream:
        stream.seek(HEADER.size)
        record_index = 0
        while raw_header := stream.read(RECORD_HEADER.size):
            record_type, payload_size = RECORD_HEADER.unpack(raw_header)
            payload = stream.read(payload_size)

            if record_type == PUSH_RUN:
                fields = unpack_fields(payload, 9, "push-run")
                frame, host, base, get, put, state, dcount, subroutine, limit = fields
                host_mode = bool(host)
                run_base = base
                replay.begin_run(fields)
                get_offset = normalize_run_address(get, host_mode, base)
                put_offset = normalize_run_address(put, host_mode, base)
                subroutine_offset = normalize_run_address(subroutine, host_mode, base)
                signature: tuple[object, ...] = (
                    frame,
                    host_mode,
                    get_offset,
                    put_offset,
                    state,
                    dcount,
                    subroutine_offset,
                    limit,
                )
                if strict_addresses:
                    signature += (base, get, put, subroutine)
                details = {
                    "frame": frame,
                    "host_mode": host_mode,
                    "base": base,
                    "get": get,
                    "put": put,
                    "get_offset": get_offset,
                    "put_offset": put_offset,
                    "state": state,
                    "dcount": dcount,
                    "subroutine": subroutine,
                    "limit": limit,
                }
                category = "push_runs"
            elif record_type == PUSH_WORD:
                frame, address, word = unpack_fields(payload, 3, "push-word")
                address_offset = normalize_run_address(address, host_mode, run_base)
                method_data = ((replay.state & 0x1FFC0000) >> 18) != 0
                normalized_word = normalize_control_word(word, host_mode, run_base, method_data)
                replay.push_word(frame, address, word)
                signature = (frame, address_offset, normalized_word)
                if strict_addresses:
                    signature += (address, word)
                details = {
                    "frame": frame,
                    "address": address,
                    "address_offset": address_offset,
                    "word": word,
                }
                if normalized_word != word:
                    details["normalized_word"] = normalized_word
                category = "push_words"
            elif record_type == METHOD:
                frame, subchannel, method, data = unpack_fields(payload, 4, "method")
                signature = (frame, subchannel, method, data)
                details = {
                    "frame": frame,
                    "subchannel": subchannel,
                    "method": method,
                    "data": data,
                }
                category = "methods"
            elif record_type == MEMORY:
                address, size, crc = unpack_fields(payload, 3, "memory")
                signature = (size, crc)
                if strict_addresses:
                    signature += (address,)
                details = {"address": address, "size": size, "crc32": crc}
                category = "memory"
            elif record_type == SCANOUT:
                frame, address, width, height, crc, size = unpack_fields(payload, 6, "scanout")
                signature = (frame, width, height, crc, size)
                if strict_addresses:
                    signature += (address,)
                details = {
                    "frame": frame,
                    "address": address,
                    "width": width,
                    "height": height,
                    "crc32": crc,
                    "size": size,
                }
                category = "scanouts"
            elif record_type == RAMIN:
                size, crc = unpack_fields(payload, 2, "RAMIN")
                signature = (size, crc)
                details = {"size": size, "crc32": crc}
                category = "ramin"
            elif record_type == PGRAPH_STATE:
                frame, index, *words = unpack_fields(payload, 6, "PGRAPH state")
                signature = (frame, index, *words)
                details = {"frame": frame, "index": index, "words": words}
                category = "pgraph_state"
            elif record_type == FINISH:
                target, completed, count, truncated, output_crc = unpack_fields(
                    payload, 5, "finish"
                )
                signature = (target, completed, truncated, output_crc)
                details = {
                    "target_frame": target,
                    "completed_frame": completed,
                    "record_count": count,
                    "truncated": bool(truncated),
                    "output_crc32": output_crc,
                }
                category = "finish"
            else:
                crc = zlib.crc32(payload) & 0xFFFFFFFF
                signature = (record_type, payload_size, crc)
                details = {"type": record_type, "size": payload_size, "crc32": crc}
                category = "unknown"

            events.append(
                ComparisonEvent(
                    category=category,
                    record_index=record_index,
                    signature=signature,
                    details=details,
                )
            )
            record_index += 1
    return events


def event_json(event: ComparisonEvent | None) -> dict[str, object] | None:
    if event is None:
        return None
    return {
        "category": event.category,
        "record_index": event.record_index,
        **event.details,
    }


def first_divergence(
    baseline: list[ComparisonEvent], candidate: list[ComparisonEvent]
) -> dict[str, object] | None:
    shared = min(len(baseline), len(candidate))
    for index in range(shared):
        if (
            baseline[index].category != candidate[index].category
            or baseline[index].signature != candidate[index].signature
        ):
            return {
                "index": index,
                "baseline": event_json(baseline[index]),
                "candidate": event_json(candidate[index]),
            }
    if len(baseline) != len(candidate):
        return {
            "index": shared,
            "baseline": event_json(baseline[shared] if shared < len(baseline) else None),
            "candidate": event_json(candidate[shared] if shared < len(candidate) else None),
        }
    return None


def compare_captures(
    baseline_path: Path, candidate_path: Path, strict_addresses: bool = False
) -> dict[str, object]:
    baseline = comparison_events(baseline_path, strict_addresses)
    candidate = comparison_events(candidate_path, strict_addresses)
    categories = sorted({event.category for event in baseline + candidate})
    category_results: dict[str, object] = {}
    for category in categories:
        baseline_category = [event for event in baseline if event.category == category]
        candidate_category = [event for event in candidate if event.category == category]
        divergence = first_divergence(baseline_category, candidate_category)
        category_results[category] = {
            "equal": divergence is None,
            "baseline_count": len(baseline_category),
            "candidate_count": len(candidate_category),
            "first_divergence": divergence,
        }

    divergence = first_divergence(baseline, candidate)
    return {
        "schema_version": 1,
        "equal": divergence is None,
        "strict_addresses": strict_addresses,
        "baseline": str(baseline_path.resolve()),
        "candidate": str(candidate_path.resolve()),
        "baseline_records": len(baseline),
        "candidate_records": len(candidate),
        "first_divergence": divergence,
        "categories": category_results,
    }


def format_event(event: dict[str, object] | None) -> str:
    if event is None:
        return "<missing>"
    fields = []
    hexadecimal = {
        "address",
        "address_offset",
        "base",
        "crc32",
        "data",
        "get",
        "get_offset",
        "limit",
        "method",
        "normalized_word",
        "output_crc32",
        "put",
        "put_offset",
        "state",
        "subroutine",
        "word",
    }
    for key, value in event.items():
        if key in {"category", "record_index"}:
            continue
        if key in hexadecimal and isinstance(value, int):
            fields.append(f"{key}=0x{value:08X}")
        else:
            fields.append(f"{key}={value}")
    return f"{event['category']} record={event['record_index']} " + " ".join(fields)


def compare_main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        prog="nv2a_capture compare",
        description="Report the first semantic divergence between two capture bundles.",
    )
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--json", action="store_true", help="emit JSON comparison")
    parser.add_argument(
        "--strict-addresses",
        action="store_true",
        help="compare raw host, memory, and scanout addresses",
    )
    args = parser.parse_args(argv)
    try:
        result = compare_captures(args.baseline, args.candidate, args.strict_addresses)
    except (OSError, CaptureError) as error:
        print(f"nv2a_capture compare: INVALID: {error}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    elif result["equal"]:
        print(
            "nv2a_capture compare: MATCH "
            f"records={result['baseline_records']} strict_addresses={args.strict_addresses}"
        )
    else:
        divergence = result["first_divergence"]
        assert isinstance(divergence, dict)
        print(f"nv2a_capture compare: DIFFER at event {divergence['index']}")
        print(f"  baseline : {format_event(divergence['baseline'])}")
        print(f"  candidate: {format_event(divergence['candidate'])}")
        categories = result["categories"]
        assert isinstance(categories, dict)
        differing = [name for name, category in categories.items() if not category["equal"]]
        print(f"  categories: {', '.join(differing)}")
    return 0 if result["equal"] else 1


def main(argv: list[str] | None = None) -> int:
    effective_argv = list(sys.argv[1:] if argv is None else argv)
    if effective_argv and effective_argv[0] == "compare":
        return compare_main(effective_argv[1:])
    if effective_argv and effective_argv[0] == "pgraph":
        return pgraph_main(effective_argv[1:])
    if effective_argv and effective_argv[0] == "pixels":
        return pixel_main(effective_argv[1:])

    parser = argparse.ArgumentParser(
        description="Validate a CXBX NV2A capture and replay its PFIFO command stream."
    )
    parser.add_argument("capture", type=Path, help=".nv2acap bundle")
    parser.add_argument("--json", action="store_true", help="emit JSON summary")
    parser.add_argument(
        "--allow-truncated", action="store_true", help="accept a byte-limited bundle"
    )
    args = parser.parse_args(effective_argv)

    try:
        result = analyze_capture(args.capture, args.allow_truncated)
    except (OSError, CaptureError) as error:
        print(f"nv2a_capture: FAIL: {error}", file=sys.stderr)
        return 1

    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print(
            "nv2a_capture: PASS "
            f"frame={result['target_frame']} runs={result['push_runs']} "
            f"words={result['push_words']} methods={result['methods']} "
            f"memory={result['memory_bytes']} crc={result['output_crc32']}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
