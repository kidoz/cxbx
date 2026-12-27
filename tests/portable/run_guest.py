"""Check the self-test trace on two consecutive boots in the same process."""

import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> None:
    runner, fixture, *options = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix="cxbx guest ") as directory:
        pcm = Path(directory) / "samples.raw"
        if Path(fixture).stem == "devices":
            options.extend(["--pcm", str(pcm)])
        if Path(fixture).stem == "graphics":
            frame = Path(directory) / "frame.bmp"
            options.extend(["--capture", str(frame)])
        result = subprocess.run(
            [runner, fixture, "--data", directory, "--repeat", *options],
            capture_output=True,
            timeout=15,
            check=False,
        )
        expected = f"PASS portable {Path(fixture).stem}\n".encode()
        startup = b""
        if Path(fixture).stem == "devices":
            startup = b"Emu: USB XID input injection active (wButtons=0x0034).\n"
        output = startup + expected * 2
        if Path(fixture).stem == "reboot":
            output = b"PASS portable reboot cold\nPASS portable reboot warm\n"
        if result.returncode or result.stdout != output.replace(b"\n", os.linesep.encode()):
            raise RuntimeError(f"Guest execution failed {result!r}")
        if Path(fixture).stem == "devices" and pcm.read_bytes() != bytes.fromhex(
            "004000c000e00020"
        ):
            raise RuntimeError("Guest PCM capture mismatch")
        if Path(fixture).stem == "graphics":
            image = frame.read_bytes()
            offset = struct.unpack_from("<I", image, 10)[0]
            width, height, _, bits = struct.unpack_from("<iiHH", image, 18)
            if (width, abs(height), bits) != (640, 480, 32):
                raise RuntimeError("Unexpected scanout format")
            for y in range(480):
                # Pixel centers on the diagonal belong to the adjacent triangle.
                red = max(0, 63 - y)
                row = offset + (y if height < 0 else 479 - y) * 2560
                expected_row = bytes.fromhex("0000ffff") * red + bytes.fromhex("302010ff") * (
                    640 - red
                )
                if image[row : row + 2560] != expected_row:
                    raise RuntimeError(f"Unexpected scanout at row {y}")


if __name__ == "__main__":
    main()
