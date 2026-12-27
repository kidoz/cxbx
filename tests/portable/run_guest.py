"""Check the self-test trace on two consecutive boots in the same process."""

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
        if result.returncode or result.stdout != output:
            raise RuntimeError(f"Guest execution failed {result!r}")
        if Path(fixture).stem == "devices" and pcm.read_bytes() != bytes.fromhex(
            "004000c000e00020"
        ):
            raise RuntimeError("Guest PCM capture mismatch")


if __name__ == "__main__":
    main()
