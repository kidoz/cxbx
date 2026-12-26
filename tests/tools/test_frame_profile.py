# SPDX-License-Identifier: MIT
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compare_runs
import frame_profile
import present_progress


def record(frame: int, wall: int, gpu: int = 300) -> str:
    return (
        f"VULKAN| profile v=1 frame={frame} wall={wall} draw=310 texture=240 wait=1000 "
        f"acquire=3 present=110 gpu={gpu} draws=2 uploads=1 bytes=800 submits=1 reads=0\n"
    )


class FrameProfileTests(unittest.TestCase):
    def test_inclusive_scene_range(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            path = folder / "run.log"
            sample = record(0, 0) + record(1, 90000) + record(2, 2000, -1) + record(3, 4000)
            path.write_text(sample)
            result = frame_profile.frame_range(folder, 2, 3)
            self.assertEqual(result["frames"], 2)
            self.assertEqual(result["median_ms"], 3)
            self.assertEqual(result["fps"], 333.333)
            self.assertEqual(result["p95_ms"], 4)
            self.assertEqual(result["median_draws"], 2)
            self.assertEqual(result["gpu_samples"], 1)
            self.assertEqual(result["mean_ms"]["gpu"], 0.3)
            self.assertFalse((folder / "frames.html").exists())
            for bounds in ((0, 1), (3, 2), (1, 4)):
                with self.assertRaises(ValueError):
                    frame_profile.frame_range(folder, *bounds)
            for extra, last in (
                (record(4, 0), 4),
                (record(5, 4000), 5),
                (sample, 3),
                ("VULKAN| profile bad\n", 3),
            ):
                path.write_text(sample + extra)
                with self.assertRaises(ValueError):
                    frame_profile.frame_range(folder, 1, last)

    def test_scene_budget_ignores_startup_and_rejects_partial_ranges(self) -> None:
        run = {
            "provenance": {"host": "pc", "xbe": "game", "exe": "app", "dll": "runtime"},
            "settings": {"frame_profile": True},
            "log": {"batch_exit": 0},
        }
        with tempfile.TemporaryDirectory() as root:
            left, right = Path(root) / "before", Path(root) / "after"
            for folder, startup, slow in ((left, 90000, 10000), (right, 5000, 12000)):
                folder.mkdir()
                (folder / "run.log").write_text(
                    record(0, 0)
                    + record(1, startup)
                    + "".join(record(i, slow if i > 360 else 10000) for i in range(2, 386))
                )
            scene = (left / "summary.json", right, 2, 385)
            result = compare_runs.compare(run, run, 5, scene=scene)
            self.assertEqual(result["verdict"], "different")
            self.assertEqual(result["changes"], {"p95_slowdown_percent": 20})
            self.assertEqual(result["timing_ms_per_frame"][0]["scene"]["fps"], 100)
            self.assertEqual(compare_runs.compare(run, run, 25, scene=scene)["verdict"], "match")
            short = compare_runs.compare(run, run, 5, scene=(left, right, 2, 384))
            self.assertEqual(short["verdict"], "inconclusive")
            with self.assertRaisesRegex(ValueError, "incomplete"):
                compare_runs.compare(run, run, 5, scene=(left, right, 2, 386))

    def test_comparison_and_inspector(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            lines = [
                record(0, 0),
                "THREADS| tid=0xABC eip=0x000ABCDE (guest+0x9BCDE) frames=0 guest-hits=0\n",
            ]
            for i in range(1, 11):
                lines.append(f"DRAW| frame={i + 4} draw=0 DrawVertices prim=5 count=12\n")
                lines.append(record(i, i * 1000, -1 if i == 10 else 300))
            (folder / "run.log").write_text("".join(lines))
            result = frame_profile.write(folder)
            self.assertEqual(result["frames"], 10)
            self.assertEqual(result["median_ms"], 5.5)
            self.assertEqual(result["p95_ms"], 10)
            self.assertEqual(result["fast"]["wall"], 1)
            self.assertIsNone(result["slow"]["gpu"])
            self.assertEqual(result["guest_pc_samples"], {"0x000ABCDE": 1})
            self.assertEqual(result["wait_bound"], 2)
            self.assertEqual(result["gpu_samples"], 9)
            page = (folder / "frames.html").read_text(encoding="utf-8")
            for frame in (5, 14):
                name = f"draws-{frame}.html"
                self.assertIn(name, page)
                self.assertTrue((folder / name).is_file())

    def test_byte_conversion_counters(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            cost = (
                "D3DCOST| v=1 guest=1 returns=1 cpu_draw=0 deferred=0 clip=0 "
                "range=0 checks=0 stage=900 submit=0\n"
            )
            detail = "D3DTEX| v=1 byte_binds=3 palette_binds=2 texels=128 expand=100\n"
            path.write_text(record(0, 0) + cost + detail + record(1, 1500) + record(2, 400))
            rows, stats = frame_profile.scan(path)
            self.assertEqual(stats["malformed"], 0)
            self.assertEqual(rows[0]["palette_binds"], 2)
            self.assertEqual(rows[0]["texels"], 128)
            self.assertEqual(frame_profile.averages(rows)["expand"], 0.1)
            self.assertIsNone(frame_profile.averages(rows[1:])["expand"])
            for wrong in [detail, cost + detail * 2, cost + detail.replace("binds=2", "binds=4")]:
                path.write_text(record(0, 0) + wrong + record(1, 100))
                self.assertEqual(frame_profile.scan(path)[1]["malformed"], 1)

    def test_clean_raw_scanout_windows(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            path = folder / "run.log"
            raw = "".join(
                f"VKSCANOUT| v=1 frame={i} width=640 height=480 copy=750\n" + record(i, 21000, -1)
                for i in range(1, 387)
            )
            path.write_text(record(0, 0) + raw)
            stats = frame_profile.write(folder)
            self.assertEqual(stats["scanout_windows_ms"], [21.0] * 3)
            self.assertEqual(stats["gpu_samples"], 0)
            self.assertEqual(stats["fast"]["scanout"], 0.75)
            self.assertEqual(stats["worst"]["scanout_width"], 640)
            for changed in (
                raw.replace("frame=1 width", "frame=2 width", 1),
                raw.replace("width=640", "width=0", 1),
                raw + record(387, 21000),
                raw + "VKSCANOUT| v=1 frame=387 width=640 height=480 copy=1\n",
            ):
                path.write_text(record(0, 0) + changed)
                self.assertNotIn("scanout_windows_ms", frame_profile.write(folder))

    def test_texture_profile_pairs_by_presentation(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            path = folder / "run.log"
            detail = (
                "VKTEXCOST| v=1 frame=1 hits=7 cold=0 changed=1 uncached=0 "
                "reuploads=1 superseded=3 indexed=1 palette_changes=1 drains=0 decode=360 copy=20\n"
            )
            path.write_text(record(0, 0) + detail + record(1, 1500) + record(2, 400))
            rows, stats = frame_profile.scan(path)
            self.assertEqual(stats["malformed"], 0)
            self.assertEqual(rows[0]["hits"], 7)
            self.assertEqual(rows[0]["reuploads"], 1)
            self.assertEqual(rows[0]["drains"], 0)
            self.assertEqual(rows[0]["superseded"], 3)
            self.assertEqual(rows[0]["palette_changes"], 1)
            self.assertIsNone(frame_profile.averages(rows[1:])["hits"])
            report = frame_profile.write(folder)
            self.assertEqual(report["slow"]["copy"], 0.02)
            self.assertEqual(report["slow"]["decode"], 0.36)
            self.assertIn(
                "2D texture uploads", (folder / "frames.html").read_text(encoding="utf-8")
            )
            for invalid in [
                detail * 2,
                detail.replace("frame=1", "frame=2"),
                detail.replace("v=1", "v=2"),
                detail.replace("copy=20", "copy=-1"),
            ]:
                path.write_text(record(0, 0) + invalid + record(1, 100))
                self.assertEqual(frame_profile.scan(path)[1]["malformed"], 1)
            path.write_text(record(0, 0) + detail)
            self.assertEqual(frame_profile.scan(path)[1]["malformed"], 1)

    def test_missing_bad_records_and_reset(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            path = folder / "run.log"
            path.write_text(record(0, 0) + "VULKAN| profile v=2 frame=1\n")
            with self.assertRaises(ValueError):
                frame_profile.write(folder)
            path.write_text(
                record(0, 0)
                + record(2, 500)
                + record(2, 300)
                + record(0, 0)
                + record(1, 300)
                + "VULKAN| profile v=1"
            )
            result = frame_profile.write(folder)
            self.assertEqual(result["frames"], 2)
            self.assertEqual(result["missing"], 1)
            self.assertEqual(result["malformed"], 2)
            self.assertEqual(result["resets"], 1)

    def test_timeline_preserves_single_stall(self) -> None:
        rows = [dict(wall=1000, wait=0, frame=i, line=i + 1, draws=0) for i in range(900)]
        rows[811].update(wall=100000, wait=90000)
        svg = frame_profile.timeline(rows)
        self.assertEqual(svg.count("<rect "), 400)
        self.assertIn("Present 811 at line 812 | 100.000 ms", svg)

    def test_transform_and_guest_location(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            (folder / "symbols.txt").write_text(
                "title_id 0x12345678 base 0x10000\nsection .text 0x11000..0x20000\n"
                "symbol <test> 0x11001\n"
            )
            (folder / "run.log").write_text(
                record(0, 0) + "THREADS|   ret=0x00011001 (guest+0x1001)\n"
                "D3DSTAT| v=1 transform_us=12500 max_us=2500 shader=FF3311AA\n"
                + record(1, 15000)
                + record(2, 6000)
            )
            stats = frame_profile.write(folder, "12345678")
            self.assertEqual(stats["worst"]["shader"], "FF3311AA")
            self.assertEqual(stats["slow"]["transform"], 12.5)
            self.assertIsNone(stats["fast"]["transform"])
            self.assertIn("&lt;test&gt;", (folder / "frames.html").read_text())
            self.assertFalse(frame_profile.write(folder, "12345679")["guest_labels"])
            (folder / "summary.json").write_text('{"title_id":"12345678"}')
            self.assertEqual(frame_profile.write(folder)["guest_labels"], stats["guest_labels"])
            (folder / "summary.json").write_text("{")
            self.assertFalse(frame_profile.write(folder)["guest_labels"])

    def test_pacing_reference(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            path.write_text(record(0, 0) + record(1, 16667) + record(2, 16668))
            stats = frame_profile.write(path.parent)
            self.assertEqual(stats["p99_ms"], 16.668)
            self.assertEqual(stats["within_60hz"], 1)
            self.assertIn("50.0%", (path.parent / "frames.html").read_text())

    def test_guest_memory_checks(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            cost = "D3DREAD| v=1 kind=range calls=10 bytes=4294967296 us=235\n"
            path.write_text(
                record(0, 0)
                + cost
                + "D3DREAD| v=1 kind=vertices calls=100 bytes=5000 us=321\n"
                + cost
                + cost.replace("calls=10", "calls=0")
                + cost.replace("range", "<script>")
                + record(1, 20000)
            )
            stats = frame_profile.write(path.parent)
            self.assertEqual(stats["malformed"], 2)
            self.assertEqual(
                stats["read_totals"][0],
                {"kind": "range", "calls": 20, "bytes": 8589934592, "us": 470},
            )
            html = (path.parent / "frames.html").read_text()
            self.assertIn("23.500", html)
            self.assertNotIn("<script>", html)
            self.assertEqual(frame_profile.read_table({"read_totals": []}), "")

    def test_shader_totals(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            cost = (
                "VSHCOST| v=1 hash=1234ABCD draws=3 changes=2 vertices=10 tail=2 "
                "transform_us=300 execute_us=250\n"
            )
            path.write_text(
                record(0, 0)
                + cost
                + cost.replace("1234ABCD", "00000001")
                + cost
                + "VSHCOST| overflow draws=8\n"
                + cost.replace("vertices=10", "vertices=0")
                + record(1, 20000)
            )
            stats = frame_profile.write(path.parent)
            self.assertEqual(stats["malformed"], 1)
            self.assertEqual(stats["shader_draws_omitted"], 8)
            top = stats["shader_totals"][0]
            self.assertEqual(top["hash"], "1234ABCD")
            self.assertEqual(top["vertices"], 20)
            self.assertEqual(top["transform_us"], 600)
            self.assertIn("25000.0", frame_profile.shader_table(stats))

    def test_draw_breakdown(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            costs = (
                "D3DCOST| v=1 guest=2500 returns=20 cpu_draw=13000 deferred=750 clip=1000 "
                "range=2000 checks=6 stage=600 submit=1500\n"
            )
            cpu = "D3DSTAT| v=1 transform_us=7500 max_us=2500 shader=FF3311AA\n"
            path.write_text(
                record(0, 0)
                + costs
                + cpu
                + record(1, 20000)
                + costs.replace("guest=2500", "guest=-1")
                + record(2, 1000)
                + costs.replace("v=1", "v=2")
                + cpu
                + record(3, 11000)
            )
            rows, info = frame_profile.scan(path)
            self.assertEqual(info["malformed"], 1)
            self.assertEqual(rows[0]["prepare"], 3000)
            self.assertEqual(rows[1]["prepare"], -1)
            self.assertEqual(rows[2]["stage"], -1)
            values = frame_profile.averages(rows)
            self.assertEqual(values["guest"], 2.5)
            self.assertEqual(values["deferred"], 0.75)
            self.assertEqual(values["checks"], 6)
            self.assertEqual(values["returns"], 20)
            self.assertEqual(values["prepare"], 3)

    def test_bounded_stall_snapshot(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "run.log"
            self.assertIsNone(present_progress.capture_stall(path, 5000, 1))
            path.write_text(
                "x" * 70000 + "\nVULKAN| progress count=2 tick_ms=2500 longest_ms=100\n"
            )
            self.assertIsNone(present_progress.capture_stall(path, 4000, 1))
            snapshot = present_progress.capture_stall(path, 4001, 1)
            assert snapshot
            self.assertEqual(snapshot["after_present"], 2)
            self.assertEqual((path.parent / snapshot["log"]).stat().st_size, 65536)
