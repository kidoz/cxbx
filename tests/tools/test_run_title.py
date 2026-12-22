#!/usr/bin/env python3
# SPDX-License-Identifier: MIT

import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import run_title  # noqa: E402


class TitleProfileTests(unittest.TestCase):
    def test_guest_start_is_separate_from_probe_progress(self) -> None:
        with tempfile.TemporaryDirectory() as output:
            log = Path(output) / "run.log"
            log.write_text("Emu: Initial thread starting.\n")
            summary = run_title.summarize_log(log)
            self.assertTrue(summary["guest_started"])
            self.assertNotIn("probe_started", summary)
            log.write_text(
                "XT| #probe ds_notify\n"
                "XT| CHK  ds.play_hr expect=1 got=1 PASS\n"
                "XT| CHK  ds.stop_hr expect=1 got=0 FAIL\n"
            )
            summary = run_title.summarize_log(log)
            self.assertEqual(summary["probe_started"], "ds_notify")
            self.assertEqual(summary["last_passed_check"], "ds.play_hr")

    def test_draw_texture_collection_survives_scratch_cleanup(self) -> None:
        with tempfile.TemporaryDirectory() as output:
            dest = Path(output)
            with tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                self.assertEqual(run_title.collect_bound_textures(dest, root), [])
                source = root / "cxbx_bound_tex"
                source.mkdir()
                (source / "f00072_d0000.bmp").write_bytes(b"first")
                (source / "f00072_d10000.bmp").write_bytes(b"second")
                (source / "other.bmp").touch()
                saved = run_title.collect_bound_textures(dest, root)
            self.assertEqual(saved, ["textures/f00072_d0000.bmp", "textures/f00072_d10000.bmp"])
            self.assertEqual((dest / saved[0]).read_bytes(), b"first")
            self.assertEqual((dest / saved[1]).read_bytes(), b"second")

    def test_underground_uses_native_d3d_and_keeps_audio_and_input_hle(self) -> None:
        self.assertEqual(
            run_title.TITLE_PROFILES["45410047"],
            {"CXBX_HLE_SKIP": "D3D8", "CXBX_NV2A_RASTER": "1"},
        )

    def test_kof_uses_native_d3d_submission_and_network_startup(self) -> None:
        self.assertEqual(
            run_title.TITLE_PROFILES["534e0006"],
            {"CXBX_HLE_SKIP": "XONLINES,D3D8", "CXBX_NV2A_RASTER": "1"},
        )

    def test_samurai_uses_morton_textures_and_native_network_startup(self) -> None:
        profile = run_title.TITLE_PROFILES["534e0004"]
        self.assertEqual(profile["CXBX_NV2A_RASTER"], "1")
        self.assertEqual(profile["CXBX_HLE_SKIP"], "XONLINES")
        self.assertNotIn("CXBX_NV2A_TEXTURE_LINEAR", profile)
        self.assertNotIn("CXBX_NVNET_IRQ", profile)
        self.assertNotIn("CXBX_SURVIVE_THREAD_FAULT", profile)


class CaptureResultTests(unittest.TestCase):
    def test_parse_saved_capture(self) -> None:
        result = run_title.parse_capture_result(
            "SAVED width=656 height=519 source=desktop client=640x480 "
            "samples=19200 nonblack=0.125000 colors=47 bbox=0,68,636,408 "
            "screen=123,456 window=115,417"
        )
        self.assertTrue(result["saved"])
        self.assertEqual(result["source"], "desktop")
        self.assertEqual(result["sampled_colors"], 47)
        self.assertEqual(result["nonblack_bbox"], [0, 68, 636, 408])
        self.assertEqual(result["client_screen_origin"], [123, 456])
        self.assertTrue(run_title.capture_is_visible(result, 32))

    def test_failure_and_representative_selection(self) -> None:
        failure = run_title.parse_capture_result("NOWINDOW")
        self.assertFalse(failure["saved"])
        shots = [
            failure,
            {"saved": True, "path": "flat.png", "sampled_colors": 2, "nonblack_fraction": 0.9},
            {"saved": True, "path": "scene.png", "sampled_colors": 80, "nonblack_fraction": 0.2},
        ]
        best = run_title.select_representative_shot(shots)
        assert best is not None
        self.assertEqual(best["path"], "scene.png")

    def test_capture_completion_requires_finish_footer(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.nv2acap"
            path.write_bytes(b"header" + struct.pack("<II5I", 6, 20, 0, 0, 0, 0, 0))
            self.assertTrue(run_title.nv2a_capture_complete(path))
            path.write_bytes(b"incomplete")
            self.assertFalse(run_title.nv2a_capture_complete(path))


class LogSummaryTests(unittest.TestCase):
    def test_structured_graphics_summary(self) -> None:
        text = "\n".join(
            [
                "NVDRAW| frame=3 draw=0 clear op=0x0 count=0",
                "NVDRAW| frame=3 draw=4 inline op=0x5 count=3",
                "NVCRC| frame=3 addr=0x01588000 w=640 h=480 crc=0x89ABCDEF",
                "Emu: NV2A overlay received visible pixels (first=1)",
                "*Warning* sample",
                "EXC| sample",
            ]
        )
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "run.log"
            log.write_text(text, encoding="utf-8")
            summary = run_title.summarize_log(log)
        self.assertEqual(summary["lines"], 6)
        self.assertEqual(summary["exception_lines"], 1)
        self.assertEqual(summary["warning_lines"], 1)
        self.assertTrue(summary["overlay_visible"])
        self.assertEqual(summary["nv2a_draws_per_frame"], {"3": 5})
        self.assertEqual(summary["nv2a_crc"][0]["crc32"], "0x89ABCDEF")


if __name__ == "__main__":
    unittest.main()
