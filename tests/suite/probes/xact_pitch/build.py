"""Build xact_pitch with the Xbox XDK toolchain."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from xdk_build import BuildSpec, main

SPEC = BuildSpec(
    test_id="0xFFFF004B",
    libraries=("xacteng.lib", "dsound.lib", "xapilib.lib", "xboxkrnl.lib"),
    sound_banks=True,
    sound_tone_hz=1000,
    sound_tone_frames=22050,
    library_version="5659",
)

if __name__ == "__main__":
    sys.exit(main(__file__, SPEC))
