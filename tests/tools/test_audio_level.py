#!/usr/bin/env python3
# SPDX-License-Identifier: MIT

import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import audio_level  # noqa: E402

RATE = 44100


def pcm16_tone(
    hz: float,
    seconds: float,
    amplitude: float = 0.5,
    gains: tuple[float, float] = (1.0, 1.0),
) -> bytes:
    """A stereo 16-bit tone; `gains` scales it per channel."""
    frames = int(seconds * RATE)
    samples = []
    for n in range(frames):
        value = amplitude * math.sin(2.0 * math.pi * hz * n / RATE)
        samples += (int(value * gains[0] * 32767), int(value * gains[1] * 32767))
    return struct.pack(f"<{len(samples)}h", *samples)


def silence16(seconds: float) -> bytes:
    return bytes(int(seconds * RATE) * 4)


def wav_format(data: bytes) -> tuple[int, int, int, int]:
    """(format tag, channels, rate, bits) of a canonical 44-byte-header RIFF/WAVE file."""
    assert struct.unpack_from("<4sI4s4sI", data) == (b"RIFF", len(data) - 8, b"WAVE", b"fmt ", 16)
    assert struct.unpack_from("<4sI", data, 36) == (b"data", len(data) - 44)
    tag, channels, rate = struct.unpack_from("<HHI", data, 20)
    bits = struct.unpack_from("<H", data, 34)[0]
    return tag, channels, rate, bits


class CaptureErrorTests(unittest.TestCase):
    def test_duplicate_endpoint_keeps_the_failing_operation_and_hresult(self) -> None:
        with self.assertRaisesRegex(
            audio_level.AudioCaptureError,
            "Activate failed: HRESULT 0x800706CC .*RPC_S_DUPLICATE_ENDPOINT",
        ):
            audio_level._check(0x800706CC - (1 << 32), "Activate")

    def test_other_errors_and_success(self) -> None:
        with self.assertRaisesRegex(
            audio_level.AudioCaptureError, "^Open failed: HRESULT 0x80004005$"
        ):
            audio_level._check(0x80004005 - (1 << 32), "Open")
        audio_level._check(1, "Open")


class FormatTests(unittest.TestCase):
    def test_pcm16_waveformatex(self) -> None:
        blob = struct.pack("<HHIIHHH", 1, 2, 48000, 48000 * 4, 4, 16, 0)
        fmt = audio_level.decode_format(blob)
        self.assertEqual((fmt.channels, fmt.sample_rate, fmt.sample_format), (2, 48000, "h"))
        self.assertEqual((fmt.block_align, fmt.full_scale), (4, 32768.0))

    def test_extensible_float_mix_format(self) -> None:
        # What a float32 shared-mode endpoint reports.
        subformat = struct.pack("<IHH", 3, 0, 0x0010) + bytes.fromhex("800000aa00389b71")
        blob = struct.pack("<HHIIHHH", 0xFFFE, 2, 48000, 48000 * 8, 8, 32, 22)
        blob += struct.pack("<HI", 32, 3) + subformat
        fmt = audio_level.decode_format(blob)
        self.assertEqual((fmt.sample_format, fmt.block_align, fmt.full_scale), ("f", 8, 1.0))
        self.assertEqual(fmt.wav_fields(), (3, 32))

    def test_unsupported_mix_format_is_an_error(self) -> None:
        blob = struct.pack("<HHIIHHH", 1, 2, 48000, 0, 4, 24, 0)
        with self.assertRaises(audio_level.AudioCaptureError):
            audio_level.decode_format(blob)


class LevelTests(unittest.TestCase):
    def test_sine_levels(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        samples = audio_level.decode_samples(pcm16_tone(1000.0, 1.0, amplitude=0.5), fmt)
        levels = audio_level.block_levels(samples, fmt, 0, len(samples))
        self.assertAlmostEqual(levels["rms_db"], 20 * math.log10(0.5 / math.sqrt(2)), delta=0.05)
        self.assertAlmostEqual(levels["peak_db"], 20 * math.log10(0.5), delta=0.05)
        self.assertEqual(levels["channel_rms_db"][0], levels["channel_rms_db"][1])

    def test_silence_reads_the_floor(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        samples = audio_level.decode_samples(silence16(0.5), fmt)
        levels = audio_level.block_levels(samples, fmt, 0, len(samples))
        self.assertEqual(levels["rms_db"], audio_level.DB_FLOOR)
        self.assertEqual(
            audio_level.block_levels(samples, fmt, 10, 11)["rms_db"], audio_level.DB_FLOOR
        )


class MeasureTests(unittest.TestCase):
    def test_tone_frequency_and_level(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        for amplitude in (0.5, 0.05):
            samples = audio_level.decode_samples(pcm16_tone(1234.5, 0.4, amplitude), fmt)
            left = samples[0::2]
            hz, level = audio_level.measure_channel(left, RATE)
            self.assertLess(abs(hz - 1234.5), 0.5, hz)
            self.assertLess(abs(level - 20 * math.log10(amplitude / math.sqrt(2))), 0.15, level)

    def test_quiet_tone_amid_a_louder_other_channel(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        samples = audio_level.decode_samples(
            pcm16_tone(440.0, 0.3, amplitude=0.5, gains=(1.0, 0.0)), fmt
        )
        _hz, loud = audio_level.measure_channel(samples[0::2], RATE)
        hz, quiet = audio_level.measure_channel(samples[1::2], RATE)
        self.assertLess(abs(loud - (-9.03)), 0.2)
        self.assertEqual((hz, quiet), (0.0, audio_level.DB_FLOOR))

    def test_short_and_noise_inputs(self) -> None:
        self.assertEqual(audio_level.measure_channel([0.0] * 10, RATE), (0.0, audio_level.DB_FLOOR))
        # A sound of any length is measured: the coarse window is the largest
        # power of two that fits it.
        fmt = audio_level.AudioFormat(2, RATE, "h")
        samples = audio_level.decode_samples(pcm16_tone(880.0, 0.2), fmt)
        hz, level = audio_level.measure_channel(samples[0::2], RATE)
        self.assertLess(abs(hz - 880.0), 1.0, hz)
        self.assertLess(abs(level - (-9.03)), 0.2, level)
        samples = audio_level.decode_samples(pcm16_tone(880.0, 0.045), fmt)
        hz, level = audio_level.measure_channel(samples[0::2], RATE)
        self.assertLess(abs(hz - 880.0), 6.0, hz)
        self.assertLess(abs(level - (-9.03)), 1.0, level)
        # White-ish content has no single tone to lock onto, but never raises.
        noise = [math.sin(n * 12.9898) * math.cos(n * 78.233) for n in range(2048)]
        _hz, level = audio_level.measure_channel(noise, RATE)
        self.assertLessEqual(level, 0.0)


class SegmentTests(unittest.TestCase):
    def test_tones_split_on_silence_and_blips_dropped(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        data = silence16(0.3)
        data += pcm16_tone(440.0, 0.3)
        data += silence16(0.4)
        data += pcm16_tone(880.0, 0.05)  # a click: not a segment
        data += silence16(0.4)
        data += pcm16_tone(1320.0, 0.2)
        data += silence16(0.02)  # a dropout inside one sound
        data += pcm16_tone(1320.0, 0.2)
        recording = audio_level.Recording(fmt, data)
        segments = recording.segments()
        self.assertEqual([round(s.hz) for s in segments], [440, 1320])
        self.assertAlmostEqual(
            segments[1].end_seconds - segments[1].start_seconds, 0.42, delta=0.03
        )

    def test_wav_header_and_roundtrip(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        data = pcm16_tone(440.0, 0.2)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "nested" / "tone.wav"
            audio_level.Recording(fmt, data).write_wav(path)
            written = path.read_bytes()
        self.assertEqual(wav_format(written), (1, 2, RATE, 16))
        self.assertEqual(written[44:], data)


class ExpectationTests(unittest.TestCase):
    def test_ranges_defaults_and_errors(self) -> None:
        parsed = audio_level.parse_tone_expectations(
            [
                {"name": "ref", "hz": 1000},
                {"name": "quiet", "hz": 1000, "hz_tol": 0.05, "db": [-30.0, -15.0]},
                {
                    "name": "left",
                    "hz": 1000,
                    "rel_to": "ref",
                    "rel_db": 0,
                    "balance_db": [-120, -20],
                },
            ]
        )
        self.assertEqual(parsed[0].hz_tol, 0.02)
        self.assertIsNone(parsed[0].db)
        self.assertEqual(parsed[1].hz_tol, 0.05)
        self.assertEqual(parsed[1].db, (-30.0, -15.0))
        self.assertEqual(parsed[2].rel_db, (-1.5, 1.5))
        self.assertEqual(parsed[2].balance_db, (-120.0, -20.0))
        for bad in (
            [{"name": "x", "hz": 1000, "level": 3}],
            [{"name": "x"}],
            [{"name": "x", "hz": 1000, "rel_db": -20}],
            [{"name": "x", "hz": 1000, "rel_to": "nothing", "rel_db": -20}],
            [{"name": "x", "hz": 1000, "db": [1, 2, 3]}],
            ["not a table"],
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                audio_level.parse_tone_expectations(bad)

    def test_report_passes_and_fails(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        data = silence16(0.2)
        data += pcm16_tone(1000.0, 0.3)
        data += silence16(0.4)
        data += pcm16_tone(500.0, 0.3, amplitude=0.05, gains=(1.0, 0.0))
        recording = audio_level.Recording(fmt, data)
        expectations = audio_level.parse_tone_expectations(
            [
                {"name": "ref", "hz": 1000, "db": [-10.0, -8.0]},
                {"name": "half", "hz": 250, "rel_to": "ref", "rel_db": -20.0},
            ]
        )
        lines = audio_level.check_tones(recording, expectations)
        self.assertEqual(lines[0], "AUDIO segments expect=2 got=2 PASS")
        self.assertTrue(lines[1].endswith("PASS"), lines[1])
        self.assertTrue(lines[2].endswith("PASS"), lines[2])
        # The tone is 500 Hz, not the 250 Hz asked for: the frequency check
        # fails, the relative level (which is fine) still reports.
        self.assertTrue(lines[3].endswith("FAIL"), lines[3])
        self.assertTrue(lines[4].endswith("PASS"), lines[4])
        self.assertEqual(audio_level.failed(lines), 1)

        wrong_count = audio_level.check_tones(recording, expectations[:1])
        self.assertEqual(wrong_count[0], "AUDIO segments expect=1 got=2 FAIL")

    def test_balance_of_a_one_sided_tone(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        data = silence16(0.1) + pcm16_tone(440.0, 0.3, gains=(1.0, 0.0)) + silence16(0.1)
        data += pcm16_tone(440.0, 0.3, gains=(0.0, 1.0)) + silence16(0.1)
        left, right = audio_level.Recording(fmt, data).segments()
        self.assertLess(left.balance_db, -60.0)
        self.assertGreater(right.balance_db, 60.0)


class SummaryTests(unittest.TestCase):
    def test_continuity_excludes_edge_silence_and_short_pauses(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        active = struct.pack("<hh", 5000, 0) * (RATE // 10)
        data = silence16(0.25) + active + silence16(0.05) + active
        data += silence16(0.06) + active + silence16(0.12) + active + silence16(0.3)
        result = audio_level.Recording(fmt, data).continuity()
        self.assertEqual(result["first_active_ms"], 250)
        self.assertEqual(result["quiet_intervals"], 2)
        self.assertEqual(result["longest_quiet_ms"], 120)
        self.assertEqual(result["total_quiet_ms"], 180)
        quiet = audio_level.Recording(fmt, silence16(0.1)).continuity()
        self.assertIsNone(quiet["first_active_ms"])
        self.assertIsNone(quiet["longest_quiet_ms"])

    def test_summary_counts_loud_seconds(self) -> None:
        fmt = audio_level.AudioFormat(2, RATE, "h")
        data = silence16(1.0) + pcm16_tone(440.0, 1.0, amplitude=0.5) + silence16(1.0)
        summary = audio_level.Recording(fmt, data).summary()
        self.assertEqual(summary["duration_seconds"], 3.0)
        self.assertEqual(summary["active_seconds"], 1)
        self.assertAlmostEqual(summary["active_mean_rms_db"], -9.03, delta=0.1)
        self.assertEqual(summary["peak_db"], -6.02)
        self.assertEqual(len(summary["second_levels"]), 3)


class CommandLineTests(unittest.TestCase):
    def test_help_has_no_side_effects(self) -> None:
        # --help exits before any endpoint is opened.
        with self.assertRaises(SystemExit) as raised:
            audio_level.main(["--help"])
        self.assertEqual(raised.exception.code, 0)


if __name__ == "__main__":
    unittest.main()
