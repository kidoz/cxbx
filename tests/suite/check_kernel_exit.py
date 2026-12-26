"""Verify process status and the opt-in QuickReboot return path after building kernel_exit."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    source = Path(__file__).parent / "probes/kernel_exit/bin/default.xbe"
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        xbe = root / "default.xbe"
        xbe.write_bytes(source.read_bytes())
        for mode, expected, message in (
            ("normal", 0, "HalReturnToFirmware(2)"),
            ("fatal", 3, "KeBugCheck code=0x00001234"),
            ("bypass", 3, "KeBugCheck code=0x00005678"),
        ):
            marker = root / "bugcheck.test"
            marker.unlink(missing_ok=True)
            env = os.environ.copy()
            env.pop("CXBX_SURVIVE_BUGCHECK", None)
            env.pop("CXBX_SOFTMOD_BYPASS", None)
            if mode == "fatal":
                marker.touch()
            if mode == "bypass":
                env["CXBX_SOFTMOD_BYPASS"] = "1"
            log = root / f"{mode}.log"
            result = subprocess.run([sys.argv[1], "--run", xbe, "--log", log], env=env, timeout=25)
            print(mode, result.returncode)
            if result.returncode != expected or message not in log.read_text(errors="replace"):
                raise RuntimeError(f"{mode} expected status {expected} and {message}")


if __name__ == "__main__":
    main()
