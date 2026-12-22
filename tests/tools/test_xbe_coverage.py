# SPDX-License-Identifier: MIT
import contextlib
import io
import json
import struct
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools/xdkaudit"))

import sample_probe  # noqa: E402

import xbe_coverage  # noqa: E402
from xbe_metadata import THUNK_MASKS, Image  # noqa: E402


def xbe(*ordinals: int, debug: bool = False) -> bytes:
    buf = bytearray(1024)
    buf[:4] = b"XBEH"
    struct.pack_into("<III", buf, 0x104, 0x10000, 512, 1024)
    struct.pack_into("<II", buf, 0x11C, 1, 0x10180)
    struct.pack_into("<I", buf, 0x158, 0x10200 ^ THUNK_MASKS[int(debug)])
    struct.pack_into("<6I", buf, 0x180, 4, 0x10200, 512, 512, 512, 0x101C0)
    buf[0x1C0:0x1C5] = b".text"
    for i, ordinal in enumerate(ordinals):
        struct.pack_into("<I", buf, 512 + 4 * i, 0x80000000 | ordinal)
    return bytes(buf)


class CoverageTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.path = self.root / "default.xbe"

    def test_import_bounds_and_formats(self) -> None:
        for debug in (False, True):
            self.path.write_bytes(xbe(207, 197, 207, debug=debug))
            self.assertEqual(Image(self.path).imports(), [197, 207])
        for bad in (b"XBEH", xbe(7)[:-1], xbe(367), xbe(*([7] * 128))):
            self.path.write_bytes(bad)
            with self.assertRaises(ValueError):
                Image(self.path).imports()
        unknown = bytearray(xbe(7))
        struct.pack_into("<I", unknown, 0x158, 0)
        self.path.write_bytes(unknown)
        self.assertIsNone(Image(self.path).imports())

    def test_disc_dedup_and_missing_probe(self) -> None:
        data = xbe(197, 207)
        self.path.write_bytes(data)
        iso = self.root / "disc.iso"
        with iso.open("wb") as stream:
            stream.seek(32 * 2048)
            stream.write(b"MICROSOFT*XBOX*MEDIA" + struct.pack("<II", 33, 2048))
            stream.seek(33 * 2048)
            stream.write(struct.pack("<HHIIBB", 0, 0, 34, len(data), 0, 11) + b"DEFAULT.XBE")
            stream.seek(34 * 2048)
            stream.write(data)
        probes = self.root / "probes"
        binary = probes / "fileio/bin"
        binary.mkdir(parents=True)
        (binary.parent / "Makefile").touch()
        (binary / "default.xbe").write_bytes(xbe(207))
        (probes / "missing").mkdir()
        (probes / "missing/build.py").touch()
        report = xbe_coverage.kernel_report([self.path, iso], probes)
        self.assertEqual(len(report["images"]), 1)
        self.assertTrue(report["incomplete_probe_set"])
        self.assertEqual(report["unprobed"], 1)
        self.assertEqual(report["imports"][0]["ordinal"], 197)
        self.assertEqual(report["imports"][1]["probes"], ["fileio"])

    def test_join_log_and_map(self) -> None:
        self.path.write_bytes(xbe(1))
        log = self.root / "run.log"
        log.write_text(
            "Locating HLE Information for XAPILIB 1.0.5849...Found\n"
            "HLE| miss entry=2\nHLE| patch entry=3 addr=0x10270 redirect=0x1234 flags=0\n"
            "HLE| patch entry=4 addr=0x10280 redirect=0x00000000 flags=0\n"
        )
        symbols = self.root / "sdk.map"
        symbols.write_text("0x10270 _Test@4 (12B) !!\n")
        report = xbe_coverage.hle_report(self.path, False, log, symbols, [])
        events = report["runtime"]["XAPILIB 1.0.5849"]
        self.assertEqual(events["misses"], [2])
        self.assertEqual(len(events["xrefs"]), 1)
        self.assertTrue(report["addresses"][0]["sdk"]["suspect"])
        self.assertTrue(report["addresses"][0]["observed_hook"])
        (self.root / "summary.json").write_text(json.dumps({"provenance": {"xbe": "another"}}))
        with self.assertRaises(ValueError):
            xbe_coverage.hle_report(self.path, False, log, None, [])

    def test_generate_new_probe_once(self) -> None:
        base = self.root / "Samples/Xbox"
        base.mkdir(parents=True)
        (base / "demo.vcproj").write_text(
            '<Project><Configuration Name="Release|Xbox">'
            '<Tool Name="VCLinkerTool" AdditionalDependencies="xapilib.lib xboxkrnl.lib"/>'
            "</Configuration></Project>"
        )
        for name in ("xapilib.lib", "xboxkrnl.lib"):
            lib = self.root / "xbox/lib" / name
            lib.parent.mkdir(parents=True, exist_ok=True)
            lib.touch()
        dest = self.root / "tests/suite/probes/demo"
        dest.parent.mkdir(parents=True)
        argv = [
            "tool",
            "demo.vcproj",
            "--name",
            "demo",
            "--test-id",
            "0xffff0099",
            "--function",
            "XGetVideoFlags",
            "--expected",
            "0",
            "--xdk-root",
            str(self.root),
        ]
        with (
            patch.object(sample_probe.xdk_audit, "REPO_ROOT", self.root),
            patch.object(sys, "argv", argv),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            self.assertEqual(sample_probe.main(), 0)
            self.assertFalse(dest.exists())
            argv.append("--write")
            self.assertEqual(sample_probe.main(), 0)
            self.assertEqual(sample_probe.main(), 2)
        compile((dest / "build.py").read_text(), "build.py", "exec")
        self.assertIn('xt_begin("demo")', (dest / "main.cpp").read_text())
        self.assertEqual(tomllib.loads((dest / "probe.toml").read_text())["tags"], ["xdk"])
        with self.assertRaises(ValueError):
            sample_probe.libraries(self.root, Path("../escape.vcproj"), "Release|Xbox")


if __name__ == "__main__":
    unittest.main()
