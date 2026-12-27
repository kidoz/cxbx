"""Exercise guest loading, kernel dispatch, scanout and same-process restart."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> None:
    runner, fixture, *options = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix="cxbx guest ") as directory:
        root = Path(directory)
        data = root / "data"
        capture = root / "frame.bmp"
        command: list[str | Path] = [
            runner,
            fixture,
            "--data",
            data,
            "--capture",
            capture,
            "--repeat",
            *options,
        ]
        result = subprocess.run(command, capture_output=True, timeout=15, check=False)
        expected = b"PASS portable storage and scanout\n"
        if result.returncode or result.stdout != (expected * 2).replace(b"\n", os.linesep.encode()):
            raise RuntimeError(f"Guest execution failed {result!r}")
        if (data / "TDATA/12345678/storage.trace").read_bytes() != expected:
            raise RuntimeError("Guest trace mismatch")
        if capture.read_bytes()[54:] != bytes.fromhex("834217ff") * (640 * 480):
            raise RuntimeError("Guest frame mismatch")

        # Fail explicitly when the image needs services beyond this runner.
        for offset, value, reason in (
            (0x1F00, 0x8000016F, b"Unsupported Xbox kernel ordinal 367"),
            (0x12C, 0x11400, b"Guest TLS"),
            (0x128, 0, b"XBE entry or kernel imports"),
        ):
            image = bytearray(Path(fixture).read_bytes())
            image[offset : offset + 4] = value.to_bytes(4, "little")
            unsupported = root / "unsupported.xbe"
            unsupported.write_bytes(image)
            result = subprocess.run(
                [runner, unsupported, "--data", data], capture_output=True, timeout=10, check=False
            )
            if result.returncode != 1 or reason not in result.stderr:
                raise RuntimeError(f"Unexpected rejection for {reason!r} in {result!r}")


if __name__ == "__main__":
    main()
