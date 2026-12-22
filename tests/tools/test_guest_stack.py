# SPDX-License-Identifier: MIT
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import compat_dashboard
import guest_stack
import trace_crashes


class StackTests(unittest.TestCase):
    def test_explicit_chain_is_bounded_and_thread_local(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            lines = [
                "Emu (0x1): Vectored exception [0xC0000005]@0x10000",
                "Emu (0x1): Vectored ESP=0x1000 EBP=0x1010",
                "Emu (0x2): Vectored chain[0] ebp=0x1010 next=0x0 ret=0xBAD",
                "Emu (0x1): Vectored chain[0] ebp=0x1010 next=0x1110 ret=0x12345",
                "Emu (0x1): Vectored chain[1] ebp=0x1110 next=0x1010 ret=0x12346",
            ]
            (folder / "run.log").write_text("\n".join(lines))
            result = trace_crashes.identify(folder, {"log": {"batch_exit": 0xC0000005}})
            assert result
            stack = result["stack"]
            self.assertEqual([x["return_address"] for x in stack["frames"]], [0x12345, 0x12346])
            self.assertEqual(stack["stop"], "non-advancing frame pointer")
        links = ["ESP=0x1000 EBP=0x1000"] + [
            f"chain[{i}] ebp={4096 + i * 8:#x} next={4104 + i * 8:#x} ret=0x10000"
            for i in range(25)
        ]
        self.assertEqual(len(guest_stack.unwind(links, 0, None, None)["frames"]), 24)

    def test_archived_call_sites_and_hash(self) -> None:
        raw = bytes.fromhex("9090909090909090e8f3ffffff90")
        region = SimpleNamespace(
            executable=True,
            name=".text",
            address=0x10000,
            stored=len(raw),
            length=len(raw),
            offset=0,
        )
        image = SimpleNamespace(raw=raw, regions=[region])
        entries = [
            "ESP=0x1000 EBP=0x1004",
            "stack: 0x1000d 0x1020 0x1000d",
            "bytes: " + "0x90 " * 8,
        ]
        with patch.object(guest_stack, "Image", return_value=image):

            def walk(digest: str | None) -> guest_stack.Row:
                return guest_stack.unwind(entries, 0x10000, Path("game.xbe"), digest)

            result = walk(hashlib.sha256(raw).hexdigest())
            self.assertEqual(result["identity"], "sha256")
            self.assertEqual(result["frames"][0]["target"], 0x10000)
            self.assertEqual([r["slot"] for r in result["scan_candidates"]], [0])
            self.assertEqual(walk(None)["identity"], "fault bytes only")
            with self.assertRaises(ValueError):
                walk("0" * 64)
            region.name = ".data"
            with self.assertRaises(ValueError):
                walk(None)

    def test_dashboard_escapes_text_and_rejects_outside_images(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / "batch/run").mkdir(parents=True)
            (root / "secret.png").touch()
            row = compat_dashboard.render_row(
                root / "batch",
                dict(
                    name="<script>",
                    attempt=1,
                    status="fail",
                    directory="run",
                    summary="run/summary.json",
                    diagnosis={"shot": "../../secret.png", "missing": "<&"},
                ),
            )
            self.assertNotIn("<script>", row)
            self.assertNotIn("secret.png", row)
            self.assertIn("&lt;&amp;", row)
