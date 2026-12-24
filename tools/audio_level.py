#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""audio_level - measure what the emulator actually sent to the speakers.

The DSound emulation tracks pitch, mix-bin volumes and voice volume, and none
of that is visible in a screenshot or a guest trace. This module captures the
default render endpoint's loopback (WASAPI through ctypes, no dependencies),
which carries exactly what the emulator's host DirectSound buffers play, and
turns it into numbers:

  * per-second RMS/peak levels in dBFS, overall and per channel, for title
    baselines (tools/run_title.py --audio-levels);
  * tone segments -- contiguous sound, split on silence -- with their
    frequency, level and left/right balance, for probes that state what must be
    heard (`[[audio_tone]]` in probe.toml, checked by tools/xtest).

    python tools/audio_level.py --seconds 5                  # this machine's floor
    python tools/audio_level.py --seconds 10 --wav out.wav --out levels.json

Loopback carries every sound on the endpoint, so audio from another
application during a measurement shows up as extra segments or raised levels.
While the endpoint renders nothing it emits no packets; the recorder fills such
idle spans with silence by wall clock, so the gaps a probe leaves between tones
stay gaps. Levels are RMS unless named peak; a full-scale sine reads -3.01 dBFS.
"""

import argparse
import array
import ctypes
import io
import json
import math
import struct
import subprocess
import sys
import threading
import time
import tomllib
from collections.abc import Callable, Sequence
from ctypes import wintypes
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
from typing import Any, cast

# What digital silence reports, in dBFS.
DB_FLOOR = -120.0
# A segment shorter than this is a click, not a tone.
MIN_SEGMENT_SECONDS = 0.12
# Silence shorter than this inside a sound does not end it.
MERGE_GAP_SECONDS = 0.06
# Frames this loud count as sound.
DEFAULT_THRESHOLD_DB = -60.0
# Loopback delivers nothing while the endpoint is idle. Once the recording
# trails the wall clock by more than this, the missing span is idle time.
IDLE_SLACK_SECONDS = 0.25
# Coarse spectrum length for the tone search; 4096 points is 85 ms at 48 kHz.
SPECTRUM_POINTS = 4096

CLSID_MMDEVICE_ENUMERATOR = "BCDE0395-E52F-467C-8E3D-C4579291692E"
IID_IMMDEVICEENUMERATOR = "A95664D2-9614-4F35-A746-DE8DB63617E6"
IID_IAUDIOCLIENT = "1CB9AD4C-DBFA-4C32-B178-C2F568A703B2"
IID_IAUDIOCAPTURECLIENT = "C8ADBD64-E71E-48A0-A4DE-185C395CD317"
COINIT_MULTITHREADED = 0
RPC_E_CHANGED_MODE = -2147417850
CLSCTX_ALL = 0x17
AUDCLNT_STREAMFLAGS_LOOPBACK = 0x00020000
AUDCLNT_BUFFERFLAGS_SILENT = 0x2


class AudioCaptureError(RuntimeError):
    """The default render endpoint could not be captured."""


# ---------------------------------------------------------------------------
# numbers
# ---------------------------------------------------------------------------
def db(value: float) -> float:
    """`value` as a dBFS level; silence reads DB_FLOOR instead of minus infinity."""
    return DB_FLOOR if value <= 0.0 else max(DB_FLOOR, 20.0 * math.log10(value))


@dataclass(frozen=True)
class AudioFormat:
    """The PCM layout of a capture."""

    channels: int
    sample_rate: int
    sample_format: str  # array typecode: "f" float32, "h" int16, "i" int32

    @property
    def block_align(self) -> int:
        return self.channels * array.array(self.sample_format).itemsize

    @property
    def full_scale(self) -> float:
        if self.sample_format == "f":
            return 1.0
        return float(1 << (8 * array.array(self.sample_format).itemsize - 1))

    def wav_fields(self) -> tuple[int, int]:
        """(WAVE_FORMAT tag, bits per sample) for a WAV header."""
        bits = 8 * array.array(self.sample_format).itemsize
        return (3 if self.sample_format == "f" else 1), bits


def decode_format(data: bytes) -> AudioFormat:
    """The AudioFormat of a WAVEFORMATEX (or WAVEFORMATEXTENSIBLE) blob."""
    if len(data) < 18:
        raise AudioCaptureError(f"mix format is only {len(data)} bytes")
    tag, channels, rate, _rate_bytes, block_align, bits, extra = struct.unpack_from(
        "<HHIIHHH", data
    )
    if tag == 0xFFFE and extra >= 22 and len(data) >= 40:
        tag = struct.unpack_from("<I", data, 24)[0]
    sample_format = {1: {16: "h", 32: "i"}, 3: {32: "f"}}.get(tag, {}).get(bits)
    if sample_format is None or channels < 1 or rate < 1:
        raise AudioCaptureError(f"unsupported mix format: tag {tag}, {bits} bit, {channels} ch")
    if block_align != channels * array.array(sample_format).itemsize:
        raise AudioCaptureError(f"mix format block align {block_align} does not match its type")
    return AudioFormat(channels, rate, sample_format)


def decode_samples(data: bytes, fmt: AudioFormat) -> array.array[float]:
    """Interleaved samples scaled to a full scale of 1.0 (typecode "d")."""
    itemsize = array.array(fmt.sample_format).itemsize
    raw = array.array(fmt.sample_format)
    raw.frombytes(data[: len(data) - len(data) % itemsize])
    return array.array("d", (v / fmt.full_scale for v in raw))


def _sum_squares(samples: Sequence[float], start: int, end: int, step: int = 1) -> float:
    part = samples[start:end:step]
    return math.sumprod(part, part)


def block_levels(
    samples: Sequence[float], fmt: AudioFormat, start: int, end: int
) -> dict[str, Any]:
    """RMS and peak dBFS of the frames in samples[start:end], overall and per channel."""
    count = (end - start) // fmt.channels * fmt.channels
    if count == 0:
        return {
            "rms_db": DB_FLOOR,
            "peak_db": DB_FLOOR,
            "channel_rms_db": [DB_FLOOR] * fmt.channels,
        }
    block = samples[start : start + count]
    frames = count // fmt.channels
    return {
        "rms_db": db(math.sqrt(math.sumprod(block, block) / count)),
        "peak_db": db(max(max(block), -min(block))),
        "channel_rms_db": [
            db(math.sqrt(_sum_squares(block, c, count, fmt.channels) / frames))
            for c in range(fmt.channels)
        ],
    }


# ---------------------------------------------------------------------------
# WASAPI loopback
# ---------------------------------------------------------------------------
class GUID(ctypes.Structure):
    _fields_ = [
        ("Data1", wintypes.DWORD),
        ("Data2", wintypes.WORD),
        ("Data3", wintypes.WORD),
        ("Data4", ctypes.c_ubyte * 8),
    ]


def _com_library() -> ctypes.WinDLL:
    if sys.platform != "win32":
        raise AudioCaptureError("WASAPI loopback needs Windows")
    library = ctypes.WinDLL("ole32", use_last_error=True)
    library.CoInitializeEx.argtypes = [ctypes.c_void_p, wintypes.DWORD]
    library.CoInitializeEx.restype = ctypes.c_long
    library.CoCreateInstance.argtypes = [
        ctypes.POINTER(GUID),
        ctypes.c_void_p,
        wintypes.DWORD,
        ctypes.POINTER(GUID),
        ctypes.c_void_p,
    ]
    library.CoCreateInstance.restype = ctypes.c_long
    library.CoTaskMemFree.argtypes = [ctypes.c_void_p]
    library.CoTaskMemFree.restype = None
    library.CoUninitialize.argtypes = []
    library.CoUninitialize.restype = None
    return library


def _guid(text: str) -> GUID:
    parts = text.strip("{}").split("-")
    return GUID(
        int(parts[0], 16),
        int(parts[1], 16),
        int(parts[2], 16),
        (ctypes.c_ubyte * 8).from_buffer_copy(bytes.fromhex("".join(parts[3:]))),
    )


def _check(hr: int, what: str) -> None:
    if hr < 0:
        code = hr & 0xFFFFFFFF
        detail = (
            " (RPC_S_DUPLICATE_ENDPOINT, Windows reported a duplicate endpoint)"
            if code == 0x800706CC
            else ""
        )
        raise AudioCaptureError(f"{what} failed: HRESULT 0x{code:08X}{detail}")


# typeshed only describes the from-address form of WINFUNCTYPE; this is its
# prototype form (return type, then the argument types).
_winfunction = cast("Callable[..., Callable[..., object]]", ctypes.WINFUNCTYPE)


def _method(
    obj: ctypes.c_void_p, slot: int, *argument_types: type[ctypes._CData]
) -> Callable[..., int]:
    """The HRESULT-returning function at a COM object's vtable slot.

    The object is its first argument, as every COM method takes it.
    """
    table = ctypes.cast(obj, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    address = ctypes.cast(table[slot], ctypes.c_void_p).value
    if address is None:
        raise AudioCaptureError(f"COM object {obj.value:#x} has a null vtable slot {slot}")
    prototype = _winfunction(ctypes.c_long, ctypes.c_void_p, *argument_types)
    return cast("Callable[..., int]", prototype(address))


def _release(obj: ctypes.c_void_p) -> None:
    """IUnknown::Release, for an object that may never have been created (a null pointer)."""
    if obj.value is not None:
        _method(obj, 2)(obj)


class LoopbackCapture:
    """A running loopback capture of the default render endpoint.

    poll() drains what has been played since the previous call. It must be
    polled often: the engine overruns its capture buffer when the client stalls.
    """

    def __init__(self) -> None:
        com = _com_library()
        # RPC_E_CHANGED_MODE: this thread is in a single-threaded apartment,
        # which still lets the multi-threaded capture thread work.
        hr = com.CoInitializeEx(None, COINIT_MULTITHREADED)
        if hr < 0 and hr != RPC_E_CHANGED_MODE:
            raise AudioCaptureError(f"CoInitializeEx failed: HRESULT 0x{hr & 0xFFFFFFFF:08X}")
        self._com: ctypes.WinDLL | None = com if hr >= 0 else None
        self._capture: ctypes.c_void_p | None = None
        self._client: ctypes.c_void_p | None = None
        enumerator = ctypes.c_void_p()
        device = ctypes.c_void_p()
        client = ctypes.c_void_p()
        capture = ctypes.c_void_p()
        try:
            _check(
                com.CoCreateInstance(
                    ctypes.byref(_guid(CLSID_MMDEVICE_ENUMERATOR)),
                    None,
                    CLSCTX_ALL,
                    ctypes.byref(_guid(IID_IMMDEVICEENUMERATOR)),
                    ctypes.byref(enumerator),
                ),
                "CoCreateInstance(MMDeviceEnumerator)",
            )
            # GetDefaultAudioEndpoint(dataFlow = eRender, role = eConsole)
            _check(
                _method(enumerator, 4, wintypes.INT, wintypes.INT, ctypes.POINTER(ctypes.c_void_p))(
                    enumerator, 0, 0, ctypes.byref(device)
                ),
                "GetDefaultAudioEndpoint",
            )
            _check(
                _method(
                    device,
                    3,
                    ctypes.POINTER(GUID),
                    wintypes.DWORD,
                    ctypes.c_void_p,
                    ctypes.POINTER(ctypes.c_void_p),
                )(
                    device,
                    ctypes.byref(_guid(IID_IAUDIOCLIENT)),
                    CLSCTX_ALL,
                    None,
                    ctypes.byref(client),
                ),
                "IMMDevice::Activate(IAudioClient)",
            )
            mix_format = ctypes.c_void_p()
            _check(
                _method(client, 8, ctypes.POINTER(ctypes.c_void_p))(
                    client, ctypes.byref(mix_format)
                ),
                "IAudioClient::GetMixFormat",
            )
            try:
                assert mix_format.value is not None
                extra = ctypes.c_ushort.from_address(mix_format.value + 16).value
                self.format: AudioFormat = decode_format(ctypes.string_at(mix_format, 18 + extra))
                # Initialize(shared, LOOPBACK, 1 s buffer, default period) with
                # the mix format: loopback takes no other, and NULL is rejected.
                _check(
                    _method(
                        client,
                        3,
                        wintypes.INT,
                        wintypes.DWORD,
                        ctypes.c_longlong,
                        ctypes.c_longlong,
                        ctypes.c_void_p,
                        ctypes.c_void_p,
                    )(client, 0, AUDCLNT_STREAMFLAGS_LOOPBACK, 10_000_000, 0, mix_format, None),
                    "IAudioClient::Initialize(loopback)",
                )
            finally:
                com.CoTaskMemFree(mix_format)
            _check(_method(client, 10)(client), "IAudioClient::Start")
            _check(
                _method(client, 14, ctypes.POINTER(GUID), ctypes.POINTER(ctypes.c_void_p))(
                    client,
                    ctypes.byref(_guid(IID_IAUDIOCAPTURECLIENT)),
                    ctypes.byref(capture),
                ),
                "IAudioClient::GetService(IAudioCaptureClient)",
            )
            self._client = client
            self._capture = capture
        finally:
            # Release every interface on the owning thread before unwinding
            # its COM apartment, including failures during endpoint activation.
            if self._client is None:
                _release(capture)
                _release(client)
            _release(device)
            _release(enumerator)
            if self._client is None:
                self.close()

    def poll(self) -> bytes:
        """Everything played since the last poll, as interleaved PCM."""
        capture = self._capture
        if capture is None:
            raise AudioCaptureError("the capture is closed")
        next_size = wintypes.UINT(0)
        data = ctypes.c_void_p()
        frames = wintypes.UINT(0)
        flags = wintypes.DWORD(0)
        get_next = _method(capture, 5, ctypes.POINTER(wintypes.UINT))
        get_buffer = _method(
            capture,
            3,
            ctypes.POINTER(ctypes.c_void_p),
            ctypes.POINTER(wintypes.UINT),
            ctypes.POINTER(wintypes.DWORD),
            ctypes.c_void_p,
            ctypes.c_void_p,
        )
        release = _method(capture, 4, wintypes.UINT)
        chunks: list[bytes] = []
        while True:
            _check(get_next(capture, ctypes.byref(next_size)), "GetNextPacketSize")
            if next_size.value == 0:
                return b"".join(chunks)
            _check(
                get_buffer(
                    capture,
                    ctypes.byref(data),
                    ctypes.byref(frames),
                    ctypes.byref(flags),
                    None,
                    None,
                ),
                "IAudioCaptureClient::GetBuffer",
            )
            try:
                byte_count = frames.value * self.format.block_align
                if flags.value & AUDCLNT_BUFFERFLAGS_SILENT or data.value is None:
                    chunks.append(bytes(byte_count))
                else:
                    chunks.append(ctypes.string_at(data, byte_count))
            finally:
                _check(release(capture, frames), "IAudioCaptureClient::ReleaseBuffer")

    def stop(self) -> None:
        if self._client is not None:
            _method(self._client, 11)(self._client)

    def close(self) -> None:
        """Release the COM interfaces on the thread that opened them."""
        capture = self._capture
        client = self._client
        self._capture = None
        self._client = None
        if capture is not None:
            _release(capture)
        if client is not None:
            _release(client)
        com = self._com
        self._com = None
        if com is not None:
            com.CoUninitialize()


# ---------------------------------------------------------------------------
# analysis
# ---------------------------------------------------------------------------
@lru_cache(maxsize=8)
def _fft_tables(n: int) -> tuple[tuple[int, ...], tuple[float, ...]]:
    """Bit-reversal permutation and Hann window for a radix-2 FFT of n points."""
    bits = n.bit_length() - 1
    reverse = tuple(int(f"{i:0{bits}b}"[::-1], 2) for i in range(n))
    hann = tuple(0.5 - 0.5 * math.cos(2.0 * math.pi * i / n) for i in range(n))
    return reverse, hann


def power_spectrum(x: Sequence[float]) -> list[float]:
    """Power spectrum of a Hann-windowed real signal whose length is a power of two."""
    n = len(x)
    reverse, hann = _fft_tables(n)
    re = [x[i] * hann[i] for i in range(n)]
    im = [0.0] * n
    for i in range(n):
        j = reverse[i]
        if j > i:
            re[i], re[j] = re[j], re[i]
    length = 2
    while length <= n:
        half = length // 2
        step = -2.0 * math.pi / length
        wr, wi = math.cos(step), math.sin(step)
        for start in range(0, n, length):
            cr, ci = 1.0, 0.0
            for k in range(start, start + half):
                j = k + half
                tr = re[j] * cr - im[j] * ci
                ti = re[j] * ci + im[j] * cr
                re[j] = re[k] - tr
                im[j] = im[k] - ti
                re[k] += tr
                im[k] += ti
                cr, ci = cr * wr - ci * wi, cr * wi + ci * wr
        length *= 2
    return [re[i] * re[i] + im[i] * im[i] for i in range(n // 2)]


def goertzel_power(x: Sequence[float], sample_rate: int, hz: float) -> float:
    """Energy of `x` at `hz`, unnormalised."""
    coeff = 2.0 * math.cos(2.0 * math.pi * hz / sample_rate)
    s1 = 0.0
    s2 = 0.0
    for value in x:
        s = value + coeff * s1 - s2
        s2 = s1
        s1 = s
    return s1 * s1 + s2 * s2 - coeff * s1 * s2


def _golden_peak(score: Callable[[float], float], low: float, high: float) -> float:
    """The maximum of a unimodal score on [low, high]."""
    shrink = (math.sqrt(5.0) - 1.0) / 2.0
    a, b = low, high
    c = b - shrink * (b - a)
    d = a + shrink * (b - a)
    fc, fd = score(c), score(d)
    for _ in range(20):
        if fc > fd:
            b, d, fd = d, c, fc
            c = b - shrink * (b - a)
            fc = score(c)
        else:
            a, c, fc = c, d, fd
            d = a + shrink * (b - a)
            fd = score(d)
    return (a + b) / 2.0


def measure_channel(channel: Sequence[float], sample_rate: int) -> tuple[float, float]:
    """(frequency, level) of the dominant tone of one channel; (0, DB_FLOOR) if silent.

    The level is the RMS dBFS of that tone alone, so broadband noise does not
    raise it and a silent channel reads DB_FLOOR however loud its neighbours are.
    """
    # The coarse spectrum needs a power-of-two window; 1024 points is 21 ms
    # at 48 kHz, the shortest sound worth calling a tone.
    window = 1 << min(len(channel), SPECTRUM_POINTS).bit_length()
    window >>= 1
    if window < 1024:
        return 0.0, DB_FLOOR
    head = list(channel[:window])
    mean = math.fsum(head) / window
    head = [v - mean for v in head]
    if max(max(head), -min(head)) < 1e-7:
        return 0.0, DB_FLOOR

    spectrum = power_spectrum(head)
    bin_hz = sample_rate / window
    first = max(1, math.ceil(20.0 / bin_hz))
    last = min(len(spectrum) - 2, int(0.45 * sample_rate / bin_hz))
    peak = max(range(first, last + 1), key=spectrum.__getitem__)
    left, mid, right = (math.log(max(spectrum[i], 1e-300)) for i in (peak - 1, peak, peak + 1))
    curve = left - 2.0 * mid + right
    offset = 0.5 * (left - right) / curve if curve != 0.0 else 0.0
    coarse = (peak + offset) * bin_hz

    def score(hz: float) -> float:
        return goertzel_power(head, sample_rate, hz)

    hz = _golden_peak(score, max(20.0, coarse - 0.6 * bin_hz), coarse + 0.6 * bin_hz)

    # Amplitude by projection over up to half a second of the segment: at the
    # refined frequency, cutting the tone mid-cycle costs under 0.01 dB.
    count = min(len(channel), sample_rate // 2)
    omega = 2.0 * math.pi * hz / sample_rate
    cr, ci = math.cos(omega), math.sin(omega)
    osc_r, osc_i = 1.0, 0.0
    acc_r = acc_i = 0.0
    for value in channel[:count]:
        acc_r += value * osc_r
        acc_i -= value * osc_i
        osc_r, osc_i = osc_r * cr - osc_i * ci, osc_r * ci + osc_i * cr
    amplitude = 2.0 * math.hypot(acc_r, acc_i) / count
    return hz, db(amplitude / math.sqrt(2.0))


@dataclass(frozen=True)
class Segment:
    """One contiguous sound in a recording, measured."""

    start_seconds: float
    end_seconds: float
    hz: float  # of the loudest channel
    levels_db: tuple[float, ...]  # tone level per channel

    @property
    def level_db(self) -> float:
        return max(self.levels_db)

    @property
    def balance_db(self) -> float:
        """Right minus left, so a negative value is a left-heavy sound (0 if mono)."""
        if len(self.levels_db) < 2:
            return 0.0
        return self.levels_db[1] - self.levels_db[0]


def find_segments(
    samples: Sequence[float], fmt: AudioFormat, threshold_db: float = DEFAULT_THRESHOLD_DB
) -> list[tuple[int, int]]:
    """Sample ranges [start, end) of the sounds, merged across gaps shorter than MERGE_GAP."""
    frame = max(fmt.channels, round(fmt.sample_rate * 0.01) * fmt.channels)
    frames = len(samples) // frame
    loud = [
        db(math.sqrt(_sum_squares(samples, i * frame, (i + 1) * frame) / frame)) >= threshold_db
        for i in range(frames)
    ]
    merge = max(1, round(MERGE_GAP_SECONDS / 0.01))
    minimum = max(1, round(MIN_SEGMENT_SECONDS / 0.01))
    ranges: list[list[int]] = []
    for i, is_loud in enumerate(loud):
        if not is_loud:
            continue
        if ranges and i - ranges[-1][1] < merge:
            ranges[-1][1] = i + 1
        else:
            ranges.append([i, i + 1])
    return [(a * frame, b * frame) for a, b in ranges if b - a >= minimum]


# ---------------------------------------------------------------------------
# recording
# ---------------------------------------------------------------------------
class Recording:
    """A finished capture: PCM plus its format."""

    def __init__(self, fmt: AudioFormat, pcm: bytes) -> None:
        self.format = fmt
        self.pcm = pcm[: len(pcm) - len(pcm) % fmt.block_align]

    @property
    def frames(self) -> int:
        return len(self.pcm) // self.format.block_align

    @property
    def duration_seconds(self) -> float:
        return self.frames / self.format.sample_rate

    def samples(self) -> array.array[float]:
        return decode_samples(self.pcm, self.format)

    def continuity(self, threshold_db: float = DEFAULT_THRESHOLD_DB) -> dict[str, Any]:
        """Measure internal quiet intervals in complete 10 ms process capture blocks."""
        rate = self.format.sample_rate
        channels = self.format.channels
        data = self.samples()
        minimum = round(MERGE_GAP_SECONDS * 100)
        first = last = None
        count = maximum = total = 0
        for index in range(self.frames * 100 // rate):
            start = index * rate // 100 * channels
            end = (index + 1) * rate // 100 * channels
            if (
                end <= start
                or db(math.sqrt(_sum_squares(data, start, end) / (end - start))) < threshold_db
            ):
                continue
            if first is None:
                first = index
            if last is not None and (gap := index - last - 1) >= minimum:
                count += 1
                maximum = max(maximum, gap)
                total += gap
            last = index
        return {
            "first_active_ms": first * 10 if first is not None else None,
            "quiet_intervals": count,
            "longest_quiet_ms": maximum * 10 if first is not None else None,
            "total_quiet_ms": total * 10 if first is not None else None,
        }

    def second_levels(self) -> list[dict[str, Any]]:
        samples = self.samples()
        rate = self.format.sample_rate
        seconds: list[dict[str, Any]] = []
        for second in range(math.ceil(self.frames / rate)):
            start = second * rate * self.format.channels
            seconds.append(
                {
                    "second": second,
                    **block_levels(
                        samples, self.format, start, start + rate * self.format.channels
                    ),
                }
            )
        return seconds

    def segments(self, threshold_db: float = DEFAULT_THRESHOLD_DB) -> list[Segment]:
        samples = self.samples()
        stride = self.format.channels
        out: list[Segment] = []
        for start, end in find_segments(samples, self.format, threshold_db):
            block = samples[start:end]
            measured = [
                measure_channel(block[c::stride], self.format.sample_rate) for c in range(stride)
            ]
            loudest = max(range(stride), key=lambda c: measured[c][1])
            out.append(
                Segment(
                    start / stride / self.format.sample_rate,
                    end / stride / self.format.sample_rate,
                    measured[loudest][0],
                    tuple(level for _hz, level in measured),
                )
            )
        return out

    def write_wav(self, path: Path) -> None:
        """Write the capture as a WAV file (IEEE float or integer PCM, as captured)."""
        tag, bits = self.format.wav_fields()
        align = self.format.block_align
        rate = self.format.sample_rate
        path.parent.mkdir(parents=True, exist_ok=True)
        fmt_chunk = struct.pack(
            "<IHHIIHH", 16, tag, self.format.channels, rate, rate * align, align, bits
        )
        header = (
            b"RIFF"
            + struct.pack("<I", 36 + len(self.pcm))
            + b"WAVEfmt "
            + fmt_chunk
            + b"data"
            + struct.pack("<I", len(self.pcm))
        )
        path.write_bytes(header + self.pcm)

    def summary(self, threshold_db: float = DEFAULT_THRESHOLD_DB) -> dict[str, Any]:
        """Levels of the whole capture, for baselines and comparisons."""
        seconds = self.second_levels()
        loud = [s for s in seconds if DB_FLOOR < s["rms_db"] and s["rms_db"] >= threshold_db]
        power = [10 ** (s["rms_db"] / 10.0) for s in loud]
        return {
            "sample_rate": self.format.sample_rate,
            "channels": self.format.channels,
            "duration_seconds": round(self.duration_seconds, 3),
            "peak_db": round(max((s["peak_db"] for s in seconds), default=DB_FLOOR), 2),
            "active_seconds": len(loud),
            "active_mean_rms_db": round(10.0 * math.log10(math.fsum(power) / len(power)), 2)
            if power
            else DB_FLOOR,
            "second_levels": [
                {
                    key: round(value, 2) if isinstance(value, float) else value
                    for key, value in second.items()
                }
                for second in seconds
            ],
        }


# Opening the endpoint can block for as long as Windows likes while a device
# is in transition; a caller waits at most this long for it.
OPEN_TIMEOUT_SECONDS = 10.0


class ProcessRecorder:
    """Capture the discovered guest process via the Windows test helper."""

    def __init__(self, helper: Path, guest_pid: int, *, prime: bool = False) -> None:
        self.helper = helper
        self.guest_pid = guest_pid
        self.prime = prime
        self.process: subprocess.Popen[bytes] | None = None
        self.opened = threading.Event()
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.data = b""
        self.error = ""
        self.started = 0.0
        self.diagnostic = ""

    def _read(self) -> None:
        process = self.process
        assert process and process.stdout and process.stderr
        with process.stdout, process.stderr:
            try:
                if process.stdout.readline(64) != b"PCM16 48000 2\n":
                    self.error = "missing process audio header"
                else:
                    self.started = time.monotonic()
                    self.opened.set()
                    # Longer recordings can flush while the guest is running.
                    chunks = bytearray()
                    reader = cast(io.BufferedReader, process.stdout)
                    while chunk := reader.read1(8192):
                        chunks.extend(chunk)
                    self.data = bytes(chunks)
                detail = process.stderr.read().decode(errors="replace").strip()
                self.diagnostic = detail
                if process.wait():
                    self.error = detail or "process audio helper failed"
            except OSError as exc:
                self.error = str(exc)
            finally:
                self.opened.set()

    def start(self, timeout: float = OPEN_TIMEOUT_SECONDS) -> None:
        try:
            self.process = subprocess.Popen(
                [str(self.helper), str(self.guest_pid), *(["--prime"] if self.prime else [])],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        except OSError as exc:
            raise AudioCaptureError(f"cannot start {self.helper}: {exc}") from exc
        self.thread.start()
        if not self.opened.wait(timeout) or self.error:
            self.stop(timeout=0.5)
            raise AudioCaptureError("process audio initialization timed out")

    def stop(self, timeout: float = 5.0) -> Recording:
        process = self.process
        if process is None or process.stdin is None:
            raise AudioCaptureError("process recording has not started")
        elapsed = time.monotonic() - self.started
        process.stdin.close()
        self.thread.join(timeout)
        if self.thread.is_alive():
            process.kill()
            process.wait()
            self.thread.join(1)
            raise AudioCaptureError("process audio helper timed out")
        if self.error or not self.data or len(self.data) % 4:
            raise AudioCaptureError(self.error or "missing or truncated process audio")
        recording = Recording(AudioFormat(2, 48000, "h"), self.data)
        if recording.duration_seconds + 0.5 < elapsed:
            raise AudioCaptureError(
                f"incomplete process audio: {recording.duration_seconds:.2f} of {elapsed:.2f} s "
                f"{self.diagnostic}"
            )
        return recording


class Recorder:
    """Captures loopback audio on its own thread until stop() returns it.

    start() raises AudioCaptureError when the default render endpoint cannot
    be opened -- absent, disabled, or not answering within OPEN_TIMEOUT_SECONDS
    -- so the caller can report that before launching anything.
    """

    def __init__(self) -> None:
        self._chunks: list[bytes] = []
        self._frames = 0
        self._stop = threading.Event()
        self._opened = threading.Event()
        self._thread: threading.Thread | None = None
        self._error: str | None = None
        self._capture: LoopbackCapture | None = None
        self._format: AudioFormat | None = None

    @property
    def format(self) -> AudioFormat:
        if self._format is not None:
            return self._format
        if self._capture is None:
            raise AudioCaptureError("no capture is open")
        return self._capture.format

    def start(self, timeout: float = OPEN_TIMEOUT_SECONDS) -> None:
        self._thread = threading.Thread(target=self._run, name="audio-level", daemon=True)
        self._thread.start()
        if not self._opened.wait(timeout):
            # Tell a worker that is still opening the endpoint to close it as
            # soon as it gets it instead of capturing for the process lifetime.
            self._stop.set()
            raise AudioCaptureError(
                f"the default render endpoint did not answer within {timeout:g} s"
            )
        if self._error is not None:
            raise AudioCaptureError(self._error)

    def _run(self) -> None:
        capture: LoopbackCapture | None = None
        try:
            capture = LoopbackCapture()
            self._capture = capture
            self._format = capture.format
            self._opened.set()
            if self._stop.is_set():
                return
            rate = capture.format.sample_rate
            align = capture.format.block_align
            slack = IDLE_SLACK_SECONDS * rate
            started: float | None = None
            while not self._stop.is_set():
                now = time.perf_counter()
                data = capture.poll()
                if data:
                    if started is None:
                        started = now
                    self._chunks.append(data)
                    self._frames += len(data) // align
                elif started is not None:
                    # Idle: fill the span the endpoint did not render.
                    missing = int((now - started) * rate - slack) - self._frames
                    if missing > 0:
                        self._chunks.append(bytes(missing * align))
                        self._frames += missing
                self._stop.wait(0.005)
        except (AudioCaptureError, OSError, ValueError) as exc:
            self._error = str(exc)
            self._opened.set()
        finally:
            if capture is not None:
                try:
                    capture.stop()
                except (AudioCaptureError, OSError, ValueError) as exc:
                    if self._error is None:
                        self._error = str(exc)
                capture.close()
                if self._capture is capture:
                    self._capture = None

    def stop(self, timeout: float = 5.0) -> Recording:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout)
            if self._thread.is_alive():
                raise AudioCaptureError(f"the audio capture did not stop within {timeout:g} s")
        if self._error is not None:
            raise AudioCaptureError(self._error)
        if self._format is None:
            raise AudioCaptureError("no capture was opened")
        return Recording(self._format, b"".join(self._chunks))


# ---------------------------------------------------------------------------
# tone expectations
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class ToneExpectation:
    """What one tone segment must look like (a probe.toml [[audio_tone]] table)."""

    name: str
    hz: float
    hz_tol: float = 0.02
    db: tuple[float, float] | None = None
    rel_to: str | None = None
    rel_db: tuple[float, float] | None = None
    balance_db: tuple[float, float] | None = None
    max_thd_percent: float | None = None


def _span(
    raw: dict[str, Any], key: str, tol_key: str, default_tol: float
) -> tuple[float, float] | None:
    """`key` as a [min, max] range: a number takes its tolerance, a pair is the range itself."""
    if key not in raw:
        return None
    value = raw[key]
    if isinstance(value, (int, float)):
        center = float(value)
        tol = float(raw.get(tol_key, default_tol))
        return center - tol, center + tol
    if isinstance(value, list) and len(value) == 2:
        return float(value[0]), float(value[1])
    raise ValueError(f"audio_tone.{key}: expected a number or a [min, max] range, got {value!r}")


def parse_tone_expectations(raw: Sequence[Any]) -> list[ToneExpectation]:
    """Validated tone expectations from parsed TOML tables; unknown keys are errors."""
    allowed = {
        "name",
        "hz",
        "hz_tol",
        "db",
        "db_tol",
        "rel_to",
        "rel_db",
        "rel_tol",
        "balance_db",
        "balance_tol",
        "max_thd_percent",
    }
    out: list[ToneExpectation] = []
    for entry in raw:
        if not isinstance(entry, dict):
            raise ValueError(f"audio_tone entry is not a table: {entry!r}")
        unknown = sorted(set(entry) - allowed)
        if unknown:
            raise ValueError(f"audio_tone: unknown key(s) {', '.join(unknown)}")
        if "name" not in entry or "hz" not in entry:
            raise ValueError("audio_tone: every entry needs a name and an hz")
        name = str(entry["name"])
        if ("rel_to" in entry) != ("rel_db" in entry):
            raise ValueError(f"audio_tone {name!r}: rel_db and rel_to go together")
        hz = float(entry["hz"])
        limit = entry.get("max_thd_percent")
        if limit is not None and (
            type(limit) not in (int, float) or not math.isfinite(limit) or limit < 0
        ):
            raise ValueError(f"audio_tone {name!r}: invalid max_thd_percent")
        if not math.isfinite(hz) or hz <= 0.0:
            raise ValueError(f"audio_tone {name!r}: hz must be a positive number")
        out.append(
            ToneExpectation(
                name=name,
                hz=hz,
                hz_tol=float(entry.get("hz_tol", 0.02)),
                db=_span(entry, "db", "db_tol", 1.5),
                rel_to=str(entry["rel_to"]) if "rel_to" in entry else None,
                rel_db=_span(entry, "rel_db", "rel_tol", 1.5),
                balance_db=_span(entry, "balance_db", "balance_tol", 1.5),
                max_thd_percent=limit,
            )
        )
    names = {expectation.name for expectation in out}
    for expectation in out:
        if expectation.rel_to is not None and expectation.rel_to not in names:
            raise ValueError(f"audio_tone {expectation.name!r}: rel_to names no entry")
    return out


def _within(value: float, span: tuple[float, float]) -> bool:
    return span[0] <= value <= span[1]


def _line(name: str, what: str, expect: str, got: float, ok: bool) -> str:
    return f"AUDIO {name} {what} expect={expect} got={got:.1f} " + ("PASS" if ok else "FAIL")


def _range_text(span: tuple[float, float]) -> str:
    return f"[{span[0]:g}, {span[1]:g}]"


def harmonic_distortion(channel: Sequence[float], rate: int, hz: float) -> float | None:
    """Estimate percent distortion from harmonics 2 through 5 of a steady sine."""
    n = len(channel)
    if hz <= 0 or hz * n < 10 * rate or 2 * hz >= rate / 2:
        return None
    # Window the segment so a partial cycle does not look like a harmonic.
    window = [v * (0.5 - 0.5 * math.cos(2 * math.pi * i / n)) for i, v in enumerate(channel)]
    fundamental = goertzel_power(window, rate, hz)
    if fundamental <= 0:
        return None
    harmonics = math.fsum(
        max(0.0, goertzel_power(window, rate, k * hz)) for k in range(2, 6) if k * hz < rate / 2
    )
    return 100 * math.sqrt(harmonics / fundamental)


def check_tones(
    recording: Recording,
    expectations: Sequence[ToneExpectation],
    threshold_db: float = DEFAULT_THRESHOLD_DB,
) -> list[str]:
    """Report lines (`AUDIO ... PASS|FAIL`) for a capture against ordered expectations.

    Segments are matched to expectations in order and by count: one extra or
    missing sound fails the capture, as does a segment that is not its tone.
    """
    segments = recording.segments(threshold_db)
    matched = list(zip(segments, expectations, strict=False))
    samples = (
        recording.samples() if any(e.max_thd_percent is not None for e in expectations) else None
    )
    same_count = len(segments) == len(expectations)
    lines = [
        f"AUDIO segments expect={len(expectations)} got={len(segments)} "
        + ("PASS" if same_count else "FAIL")
    ]
    for segment, expectation in matched:
        name = expectation.name
        tolerance = expectation.hz_tol * expectation.hz
        lines.append(
            f"AUDIO {name} hz expect={expectation.hz:g}±{tolerance:.1f} got={segment.hz:.1f} "
            + ("PASS" if abs(segment.hz - expectation.hz) <= tolerance else "FAIL")
        )
        level = segment.level_db
        if expectation.max_thd_percent is not None and samples is not None:
            rate, stride = recording.format.sample_rate, recording.format.channels
            start = round(segment.start_seconds * rate) * stride + segment.levels_db.index(level)
            end = round(segment.end_seconds * rate) * stride
            distortion = harmonic_distortion(samples[start:end:stride], rate, segment.hz)
            limit = expectation.max_thd_percent
            if distortion is None:
                lines.append(f"AUDIO {name} thd_percent unmeasurable FAIL")
            else:
                lines.append(
                    _line(name, "thd_percent", f"<={limit:g}", distortion, distortion <= limit)
                )
        if expectation.db is not None:
            lines.append(
                _line(
                    name, "db", _range_text(expectation.db), level, _within(level, expectation.db)
                )
            )
        if expectation.rel_db is not None and expectation.rel_to is not None:
            reference = next(
                (other.level_db for other, e in matched if e.name == expectation.rel_to), None
            )
            if reference is None:
                lines.append(
                    f"AUDIO {name} rel_db expect={_range_text(expectation.rel_db)} "
                    f"reference={expectation.rel_to} missing FAIL"
                )
            else:
                got = level - reference
                lines.append(
                    _line(
                        name,
                        "rel_db",
                        _range_text(expectation.rel_db),
                        got,
                        _within(got, expectation.rel_db),
                    )
                )
        if expectation.balance_db is not None:
            got = segment.balance_db
            lines.append(
                _line(
                    name,
                    "balance_db",
                    _range_text(expectation.balance_db),
                    got,
                    _within(got, expectation.balance_db),
                )
            )
    return lines


def failed(lines: Sequence[str]) -> int:
    """How many report lines did not pass; every line ends in PASS or is one."""
    return sum(1 for line in lines if not line.endswith("PASS"))


# ---------------------------------------------------------------------------
# Endpoint capture helper for the conformance suite
# ---------------------------------------------------------------------------
def _capture_worker() -> int:
    """Keep the live endpoint and its COM apartment in the helper process."""
    recorder = Recorder()
    try:
        recorder.start()
        print("ready", flush=True)
        sys.stdin.buffer.read(1)
        recording = recorder.stop()
    except AudioCaptureError as error:
        print(error, file=sys.stderr)
        return 2
    fmt = recording.format
    print(fmt.channels, fmt.sample_rate, fmt.sample_format, flush=True)
    sys.stdout.buffer.write(recording.pcm)
    return 0


class IsolatedRecorder:
    """Keep endpoint failures out of the suite process. Send PCM only over pipes."""

    def __init__(self) -> None:
        self.process: subprocess.Popen[bytes] | None = None

    def start(self) -> None:
        try:
            proc = subprocess.Popen(
                [sys.executable, str(Path(__file__).resolve()), "--capture-worker"],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        except OSError as error:
            raise AudioCaptureError(str(error)) from error
        self.process = proc
        assert proc.stdout is not None
        ready: list[bytes] = []

        def read_ready() -> None:
            assert proc.stdout is not None
            ready.append(proc.stdout.readline(32).strip())

        reader = threading.Thread(target=read_ready, daemon=True)
        reader.start()
        reader.join(OPEN_TIMEOUT_SECONDS + 3)
        if reader.is_alive():
            proc.kill()
            reader.join()
            proc.communicate()
            self.process = None
            raise AudioCaptureError("endpoint capture helper did not initialize")
        if ready != [b"ready"]:
            self._finish(2.0)
            raise AudioCaptureError("missing endpoint capture handshake")

    def _finish(self, timeout: float) -> bytes:
        proc = self.process
        if proc is None:
            raise AudioCaptureError("endpoint capture has not started")
        self.process = None
        try:
            data, error = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            proc.kill()
            proc.communicate()
            raise AudioCaptureError("endpoint capture helper timed out") from exc
        if proc.returncode:
            detail = error.decode(errors="replace").strip()
            raise AudioCaptureError(detail or f"endpoint capture helper exited {proc.returncode}")
        return data

    def stop(self) -> Recording:
        header, separator, pcm = self._finish(7.0).partition(b"\n")
        try:
            channels, rate, code = header.decode("ascii").split()
            fmt = AudioFormat(int(channels), int(rate), code)
            if (
                not separator
                or fmt.channels <= 0
                or fmt.sample_rate <= 0
                or code not in ("h", "i", "f")
                or len(pcm) % fmt.block_align
            ):
                raise ValueError
        except ValueError as exc:
            raise AudioCaptureError("invalid endpoint capture data") from exc
        return Recording(fmt, pcm)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Measure what plays on the default audio endpoint (WASAPI loopback)."
    )
    parser.add_argument("--seconds", type=float, default=5.0, help="how long to listen (default 5)")
    parser.add_argument("--wav", type=Path, help="also write the capture to this WAV file")
    parser.add_argument("--out", type=Path, help="write the level summary to this JSON file")
    parser.add_argument(
        "--tones",
        type=Path,
        help="TOML file with [[audio_tone]] tables to check the capture against",
    )
    args = parser.parse_args(argv)

    recorder = Recorder()
    try:
        recorder.start()
    except AudioCaptureError as error:
        print(f"audio: cannot capture: {error}", file=sys.stderr)
        return 2
    try:
        time.sleep(args.seconds)
    except KeyboardInterrupt:
        pass
    recording = recorder.stop()

    if args.wav:
        recording.write_wav(args.wav)
    summary = recording.summary()
    report: dict[str, Any] = {"summary": summary}
    lines: list[str] = []
    if args.tones:
        with args.tones.open("rb") as handle:
            tables = tomllib.load(handle).get("audio_tone", [])
        lines = check_tones(recording, parse_tone_expectations(tables))
        report["tones"] = lines
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    print(
        f"audio: {summary['duration_seconds']:.2f} s, peak {summary['peak_db']:.1f} dBFS, "
        f"active {summary['active_seconds']} s at {summary['active_mean_rms_db']:.1f} dBFS mean"
    )
    for line in lines:
        print(line)
    return 1 if failed(lines) else 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--capture-worker"]:
        sys.exit(_capture_worker())
    sys.exit(main())
