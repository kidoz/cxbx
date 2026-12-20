"""Regression checks for the xiso extractor's containment and cycle guards."""

import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
XISO_CANDIDATES = sorted(ROOT.glob("build*/src/xiso/xiso.exe"))
SECTOR = 2048
HEADER_OFFSET = 0x10000
MAGIC = b"MICROSOFT*XBOX*MEDIA"


def _record(name: bytes, start_sector: int, file_size: int, attributes: int) -> bytes:
    return struct.pack("<HHIIBB", 0, 0, start_sector, file_size, attributes, len(name)) + name


def _write_iso(path: Path, table: bytes, root_sector: int = 0x108) -> None:
    padded_size = ((len(table) + SECTOR - 1) // SECTOR) * SECTOR
    table = table.ljust(padded_size, b"\xff")
    header = (
        MAGIC
        + struct.pack("<II", root_sector, len(table))
        + struct.pack("<Q", 0)
        + bytes(0x7C8)
        + MAGIC
    )
    with path.open("wb") as stream:
        stream.seek(HEADER_OFFSET)
        stream.write(header)
        stream.seek(root_sector * SECTOR)
        stream.write(table)


@unittest.skipUnless(XISO_CANDIDATES, "xiso executable is not built")
class XisoSafetyTests(unittest.TestCase):
    def _run(self, *arguments: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [str(XISO_CANDIDATES[0]), *arguments],
            capture_output=True,
            text=True,
            timeout=15,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )

    def test_extract_skips_names_that_could_escape_the_destination(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cxbx-xiso-test-") as temp:
            root = Path(temp)
            destination = root / "dest"
            destination.mkdir()
            for index, name in enumerate((b"..\\outside", b"\\evil.txt", b"C:\\evil.txt")):
                iso = root / f"unsafe{index}.iso"
                attributes = 0x10 if index == 0 else 0x20
                _write_iso(iso, _record(name, 0x108 if index == 0 else 301, 2048, attributes))
                result = self._run("-x", "-d", str(destination), str(iso))
                self.assertNotEqual(result.returncode, 0, result.stderr)
            self.assertFalse((destination.parent / "outside").exists())
            self.assertFalse((destination / "evil.txt").exists())
            self.assertFalse(Path("C:/evil.txt").exists())

    def test_nested_directory_round_trip(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source, dest, image = root / "src", root / "dst", root / "sample.iso"
            nested = Path("dir/subdir/payload.bin")
            (source / nested.parent).mkdir(parents=True)
            (source / nested).write_bytes(b"nested")
            self.assertEqual(self._run("-c", str(source), str(image)).returncode, 0)
            for _ in range(2):
                result = self._run("-x", "-d", str(dest), str(image))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((dest / nested).read_bytes(), b"nested")

    def test_truncated_payload_preserves_existing_destination(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "source"
            source.mkdir()
            image = root / "sample.iso"
            original = b"data" * 4096
            (source / "file.bin").write_bytes(original)
            dest = root / "dest"
            self.assertEqual(self._run("-c", str(source), str(image)).returncode, 0)
            self.assertEqual(self._run("-V", str(image)).returncode, 0)
            self.assertEqual(self._run("-x", "-d", str(dest), str(image)).returncode, 0)
            self.assertEqual((dest / "file.bin").read_bytes(), original)
            data = image.read_bytes()
            image.write_bytes(data[: data.index(original) + 512])
            self.assertNotEqual(self._run("-V", str(image)).returncode, 0)
            self.assertNotEqual(self._run("-x", "-d", str(dest), str(image)).returncode, 0)
            self.assertEqual((dest / "file.bin").read_bytes(), original)
            self.assertEqual(list(dest.iterdir()), [dest / "file.bin"])

    def test_cyclic_directory_terminates(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cxbx-xiso-test-") as temp:
            iso = Path(temp) / "cycle.iso"
            _write_iso(iso, _record(b"loop", 0x108, 4096, 0x10))
            result = self._run("-l", str(iso))
            self.assertNotEqual(result.returncode, 0, result.stderr)
            self.assertIn("loop", result.stdout)


if __name__ == "__main__":
    unittest.main()
