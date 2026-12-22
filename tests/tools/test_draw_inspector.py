# SPDX-License-Identifier: MIT
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compat_dashboard
import diagnose
import draw_inspector
import run_audit

DRAW = (
    "DRAW| frame=72 draw=0 DrawVertices prim=5 count=12 vsh=0xABC "
    "psh=0x0000 tex0=0x1234 guest0=0xff yuv=0 op=4 arg1=0x2 "
    "vs_hash=AABBCCDD blend=1/1/16/1 z=1/0/4 alpha=1/8/0 "
    "bc=90000000 cw=7 cull=3 stencil=1/6/1/255/255/1/1/3\n"
)


class DrawTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.log = self.root / "run.log"

    def test_comparison_uses_pipeline_state_and_ignores_addresses(self) -> None:
        old = self.root / "old"
        old.write_text(DRAW)
        self.log.write_text(DRAW.replace("0x1234", "0x8765"))
        self.assertIsNone(diagnose.compare_draws(old, self.log))
        self.log.write_text(DRAW.replace("stencil=1", "stencil=0").replace("AABBCCDD", "12345678"))
        diff = diagnose.compare_draws(old, self.log)
        assert diff
        self.assertEqual(diff["changed"], ["stencil", "vs_hash"])
        self.log.write_text(DRAW.split("vs_hash=")[0] + "\n")
        self.assertIsNone(diagnose.compare_draws(old, self.log))

    def test_review_is_bounded_and_keeps_first_observation(self) -> None:
        bad = DRAW.replace("stencil=1", "stencil=0").replace("cw=7", "cw=0")
        self.log.write_text(DRAW + bad * 3)
        info = diagnose.evidence(self.log)
        self.assertEqual(info["shader_submissions"], {"AABBCCDD": 4})
        self.assertEqual(len(info["draw_review"]), 2)
        for finding in info["draw_review"].values():
            self.assertEqual((finding["line"], finding["occurrences"]), (2, 3))
        self.log.write_text(DRAW.replace("blend=1", "blend=invalid"))
        self.assertFalse(diagnose.evidence(self.log)["draw_review"])

    def test_html_binds_only_selected_frame_and_local_texture(self) -> None:
        self.log.write_text(DRAW.replace("72", "71").replace("AABBCCDD", "12345678") + DRAW * 2)
        texture = self.root / "textures" / "f00072_d0000.bmp"
        texture.parent.mkdir()
        texture.touch()
        with patch.object(draw_inspector, "MAX_ROWS", 1):
            html = draw_inspector.write(self.root, 72).read_text()
        self.assertIn("textures/f00072_d0000.bmp", html)
        self.assertIn("First 1 submissions", html)
        self.assertIn("AABBCCDD", html)
        self.assertNotIn("12345678", html)
        with self.assertRaises(ValueError):
            draw_inspector.write(self.root, 70)

    def test_profile_and_confirmed_user_data_transfers(self) -> None:
        audit = run_audit.Files(5)
        for i, line in enumerate(
            [
                b'FIO| open handle=1 path="U:\\slot\\save" status=0',
                b"FIO| write handle=1 status=0 len=4 info=4",
                b"FIO| write handle=1 status=0xc0000001 len=9 info=9",
                b"FIO| read handle=1 tid=7 status=0x103 len=4",
                b"FIO| close handle=1 status=0",
                b"FIO| read-completion handle=1 tid=7 wait=0 status=0 info=3",
            ]
        ):
            audit.observe(line, i)
        self.assertEqual(audit.totals["user_data_read_bytes"], 3)
        self.assertEqual(audit.totals["user_data_write_bytes"], 4)
        timing = diagnose.profile(
            {"frame_windows_ms": [dict(cpu_draw=1, apply=3, replay=2)]},
            dict(windows=1, mean_ms_per_frame=4),
            dict(durations_us={"a": {"total": 2}, "b": {"total": 3}}),
        )
        self.assertEqual(list(timing["elapsed_us"]), ["b", "a"])
        self.assertEqual(
            list(timing["frame_ms"]), ["vertex_transform", "apply", "replay", "cpu_draw"]
        )
        report = dict(
            findings=[],
            trace={},
            audit=audit.summary(),
            profile=timing,
            progress=dict(milestones=[], first_missing=None),
        )
        notes = compat_dashboard.details({}, report)["findings"]
        self.assertIn("User data · read · 3 bytes", notes)

    def test_dashboard_links_to_first_review_or_texture(self) -> None:
        self.log.write_text(DRAW.replace("cw=7", "cw=0"))
        gpu = diagnose.evidence(self.log)
        draw_inspector.attach(self.root, gpu)
        self.assertEqual(gpu["draw_report"], "draws-72.html")
        info = compat_dashboard.details(
            {"log": {"guest_started": True}},
            dict(
                findings=[],
                progress=dict(milestones=[], first_missing=None),
                trace={},
                gpu={**gpu, "saved_shots": 2, "visible_samples": 0},
            ),
        )
        row = compat_dashboard.render_row(
            self.root,
            dict(
                diagnosis=info,
                name="Boot",
                attempt=1,
                status="pass",
                directory=".",
                summary="summary.json",
            ),
        )
        self.assertIn('href="draws-72.html"', row)
        self.assertIn("Visible samples · 0 / 2", row)
        self.assertIn("Guest start · observed", row)
        texture_only = {"bound_textures": ["textures/f00072_d0000.bmp"]}
        draw_inspector.attach(self.root, texture_only)
        self.assertEqual(texture_only["draw_report"], "draws-72.html")
        missing = {"first_refused_draw": {"frame": 99}}
        draw_inspector.attach(self.root, missing)
        self.assertIn("draw_report_error", missing)

    def test_old_stencil_flag_and_pipeline_details(self) -> None:
        old = self.root / "old"
        old.write_text(DRAW.split("stencil=")[0] + "stencil=1\n")
        self.log.write_text(DRAW)
        self.assertIsNone(diagnose.compare_draws(old, self.log))
        old.write_text(DRAW.split("stencil=")[0] + "stencil=0\n")
        diff = diagnose.compare_draws(old, self.log)
        assert diff
        self.assertEqual(diff["changed"], ["stencil"])
